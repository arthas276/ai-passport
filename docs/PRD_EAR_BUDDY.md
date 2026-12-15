<p align="right"><a href="PRD_EAR_BUDDY.zh_CN.md">简体中文</a> | English</p>

# EAR BUDDY - Product Requirements Document

> Status: Ready for firmware implementation
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons, ES8311)
> Target branch: feature/ear-buddy (from main)
> PRD version: v2.2 (2026-12-15: SCALE and CADENCE listening modes - two
> new quiz-family modes (level cap 3; six scale kinds labeled MAJOR/MINOR/
> HARM/P.MAJ/P.MIN/BLUES with 2 options at L1, 4 at L2 and all six at L3;
> four cadence kinds V-I/IV-I/IV-V/V-vi with one fixed progression per
> level, 3/4/5 chords, the last two chords define the cadence; scale notes
> play 300 ms each, cadence chords 420 ms), review draws category-matched
> distractors and covers the new kinds, scoring identical to interval/chord;
> animated UI - a home star field confined to blank zones, pet idle blink,
> sparkles on correct answers (gold on a 10 streak), animated XP bar, one
> theme color per mode; data and growth - per-mode quiz accuracy persisted
> (blob "pa", solo answers only) and a second STATS page ACCURACY, LEGEND
> II-V tiers past LEGEND (1600/2000/2560/3200) with matching home XP line
> formats; the 14 home mode cards order fixed by the ear_home_t enum; new
> save keys "scl"/"cdl"/"pa", miss book "km" grows to 28 kinds (old 72-byte
> blobs stay readable); see 3.1/3.11/3.12/3.8/3.10/4/5/7/8/9);
> v2.1 (2026-11-18: pet interactions and a career page -
> new PLAY mode card (pet the buddy, feed treats, session mood), new
> STATS mode card (lifetime counters, miss-book total + weakest kind,
> treat bank; pure reads of the existing save), treat economy (a perfect
> quiz run banks 1 treat, cap 9, NVS key "tr", feeding never touches
> XP), pet sprites grow to 4 frames per stage (idle/blink/happy/eat;
> the two historical frames stay byte-identical, new poses reuse the
> same anatomy and palette), and a 4th audio cue (feed sparkle); mood
> is session RAM moved by quiz answers and interactions, decaying past
> 30 s idle; see 3.8/3.9/3.10/4/5/7/8/10);
> v2.0 (2026-11-12, not documented at ship time: REVIEW mistake
> trainer - the home card builds a miss pool from the persisted
> kind_miss book, miss-weighted draws with 3 same-category distractors,
> a correct answer graduates the kind and a wrong one re-enters it, an
> empty book opens ALL CLEAR, review sessions skip the auto level
> adjust; combo streak rewards (solo only): gold xN header from 3,
> combo 5 = +1 XP, combo 10 = +2 XP + the evolve fanfare; see 3.8);
> v1.10.1 (2026-11-02: stability hotfix - LVGL now draws from
> the system heap instead of the 24 KB built-in pool, which exhausted at
> screen-transition peaks (finishing a DICTATION round froze the device in
> the LVGL malloc assert); every screen entry logs free-heap watermarks);
> v1.10 (2026-11-02: replay discoverability for the quiz -
> the bottom hint pill now names UPL REPLAY on every quiz screen and the
> status line offers UPL REPLAY the moment playback ends unanswered
> (community feedback 2026-10-31); visual polish pass - uniform 232x52
> rounded hint pill on every screen with a 204 px per-line text budget
> enforced by tests/test_hint_budget.py (replaces bare bottom labels whose
> SETUP/RESET lines overflowed the 240 px panel), HOME mode card becomes a
> gold-bordered rounded card holding the name + mastery stars, quiz option
> cells gain corner radius and a filled cursor highlight, and the option
> grid resets its grading colors when the next question loads; see 5);
> v1.9 (2026-10-26: quiz levels extend to five - L4 adds wider
> intervals (m6/M6) and the minor-seventh chord m7c, L5 adds m7/M7/P8 and
> chord inversions (voicing rotated, graded on quality only); per-mode
> mastery stars on HOME; ilvl/clvl range 1-5 while pitch-flow modes keep
> 1-3; see 3.1/4/5); v1.8 (2026-10-20: weakness-weighted quiz draws from persisted
> per-kind miss counts; RHYTHM mode - hear a bar, tap it back on OK after a
> count-in, graded on onset timing; SIGHTSING mode - read the on-screen
> melody, hear only the starting note, sing the whole phrase; see 3.1/3.6/
> 3.7); v1.7 (2026-10-20: VS BATTLE mode - two players alternate 10
> interval questions on one device, the shared pet earns +1 XP per correct
> answer either way, no perfect bonus / level adjust; endgame ranks extend
> growth past Songbird - Virtuoso 320 / Master 640 / Legend 1280, reusing the
> songbird anatomy with palette shifts only); v1.6 (2026-10-18: interval quiz gains descending and harmonic
> directions - DOWN mixes in at L2, HARMONIC at L3; grading and level rules
> unchanged); v1.5 (2026-10-18: reset moved to a full-screen confirm page -
> first hold enters, a second hold within 5 s executes, any key cancels);
> v1.4 (2026-10-17: DICTATION mode — hear a melody, sing it back; see 3.4)
> Date: 2026-09-28
> Mode: user pre-authorized autonomous overnight build; AI made the listed
> default decisions; on-device verification planned next evening with user.

## 1. Product Overview

- UI name: EAR BUDDY — pocket ear-training companion + light pet-raising meta
- Internal prefix: ear_
- Fully offline; no network, no account; progress in NVS
- Proven by user: xiaozhi.me firmware runs on this hardware (Wi-Fi + mic +
  speaker verified working on the same device)
- Background: user first considered NFC door-card emulation — not possible
  (NTAG213 is a passive tag with no MCU interface); audio direction chosen;
  user picked 3 modes: interval+chord quizzes, sing-in-tune, pet growth

## 2. Hardware Facts (bsp_pins.h / specs / AGENTS)

- ESP32-C3, 8 MB flash, no PSRAM; LVGL draws from the system heap since
  v1.10.1 (the built-in graphics pool exhausted at screen-transition peaks);
  v2.2 FX use only small solid-color objects plus a few timers/animations
- No RTC time source -> no date/streak features (same as pomodoro PRD)
- sdkconfig enables Montserrat 14/20 only -> UI in English; Chinese UI
  needs lv_font_conv (node.js), deferred to v2.3 (reason and plan in
  section 9)
- ES8311: sample-rate switching via bsp_audio_set_format (close/open inside);
  blocking PCM; all audio ops serialize on one worker task
- Battery top-right per repo default convention (bsp_battery_soc(), -1 -> --%);
  SETUP also shows SOC% + cell voltage (v1.1)
- 10 s idle -> backlight 30%, any key restores 100% (repo power convention)

## 3. Modes & Rules

### 3.1 Quiz (Interval / Chord)

- From v2.2 the quiz family spans four branches: interval, chord (this
  section), scale (3.11) and cadence (3.12) - one quiz screen and key map,
  shared question/grading/level-adjust mechanics
- Session = 10 questions; roots C4-A4; direction by level (v1.6): L1
  ascending only, L2 mixes ascending/descending, L3 mixes asc/desc/harmonic;
  the answer is the interval itself, direction-independent
- Option sets by level:
  - INTERVAL: L1 {m3, M3}; L2 {m3, M3, P4, P5}; L3 {m2, M2, m3, M3, P4, P5};
    L4 {P4, P5, m6, M6} (v1.9); L5 {P5, m6, M6, m7, M7, P8} (v1.9)
  - CHORD: L1 {maj, min}; L2 {maj, min, dim, aug}; L3 {maj, min, dim, aug,
    M7, 7}; L4 {maj, min, m7c, 7} (v1.9); L5 {maj, min, dim, m7c, M7, 7}
    (v1.9)
- Chord inversions (v1.9, CHORD L5 only): the voicing rotates which chord
  tone is lowest (wrapped tones drop an octave); the answer stays the chord
  quality, exactly like direction in interval questions
- Answer flow: pick with UP/DOWN, confirm with OK; correct -> +1 XP, pet hop
  + happy blip; wrong -> correct option highlighted, correct answer replayed,
  next question; no XP loss
- Auto level per mode: session score >= 8 -> level up (max 5 for
  interval/chord, v1.9; scale/cadence max 3, v2.2; other leveled modes stay
  max 3); <= 4 -> down
  (min 1); persisted in NVS
- Combo counter display-only (no XP effect)
- Tone: additive synthesis (f + 0.40*2f + 0.18*3f, v1.3 re-tint), fast
  attack, gentle decay to ~64% + 8 ms release, 16000 Hz 16-bit mono
  (board-validated rate; 22050 distorts); interval = two notes 650 ms +
  120 ms gap (descending = higher note first, same timings; harmonic = both
  notes together 1250 ms via the chord mixer); chord = three notes
  together 1250 ms; sing target preview
  950 ms (v1.3: longer, fuller per user request); roots C4-A4 (261.6-440
  Hz, tiny-speaker friendly)

### 3.2 Sing mode

- Play target note (C4-A4), show note name, UP replays target, OK starts
  listening (max 4 s)
- 16 kHz capture -> 1024-pt autocorrelation f0 (65-600 Hz; earliest-peak +
  integer-divisor octave-safe selection, v1.1/v1.3) -> median-3 smoothing ->
  cents = 1200*log2(f0/f_target)
- PASS if |cents| <= tolerance held for 1.0 s within the 4 s window;
  tolerance L1 +/-80, L2 +/-55, L3 +/-35 cents (v1.1 re-tune: 65/45/30 still
  stalled beginners once the detector was fixed); PASS -> +2 XP
- Octave-equivalent grading (v1.2): cents fold into +/-600, so the correct
  pitch class in any octave passes; the SING status shows an OCT-LOW/
  OCT-HIGH hint when folded
- 3 failed attempts -> device plays the target note (show answer) -> next
  note; a sing session = 5 notes, then the shared RESULT page with lifetime
  totals (v1.2)
- Playback and capture both 16 kHz; format switch via bsp_audio_set_format
  serialized on the single audio worker (BSP constraint)

### 3.3 Duet mode (v1.3)

- Round-based: the user sings one 2-4 s phrase; the device transcribes it
to a note sequence, infers the key, then plays the phrase back as a duet:
  melody echo + one harmony voice; the pet hops once per note; +3 XP per
  performed duet (decision: per-duet, no fixed session length)
- Capture: same 16 kHz chain as SING (octave-safe f0 + median-3). Window
  4 s max; ends early after >= 2 confirmed notes + 0.8 s silence
- Segmentation [PURE ear_duet.c]: frame -> nearest semitone; a note is
  confirmed after 3 stable frames (~192 ms, i.e. the >= 190 ms minimum);
  within-note wobble within +/-70 cents stays one note (anti-vibrato);
  an unvoiced gap >= 350 ms closes the note; at most 12 notes kept
- Key inference [PURE]: duration-weighted pitch-class histogram (first
  and last notes add a 50% anchor bonus — melodies start/end on the tonic)
  scored against 24 major/minor templates; weak margin (leader ahead of the
  runner-up by < 10% of sung duration) or < 3 distinct classes -> fallback
  tonic = heaviest class, major (drone/simple phrases). Octave doubling needs no special case:
  pitch classes already fold octaves (an octave-low male voice works)
- Harmony (stage-gated, diatonic in the inferred key):
  Egg/Hatchling = unison echo (quieter twin voice); Chick = diatonic 3rd
  (below, above when below < C3); Fledgling = diatonic 6th (same rule);
  Songbird = per-note 3rd-or-6th chosen for smooth voice leading
  (smallest harmony step); the v1.7 virtuoso ranks keep this lead tier. Voices clamp to MIDI 48..81 (C3..A5); a voice
  above A5 folds down one octave (> 880 Hz rule)
- Playback: melody amp 0.9 + harmony amp 0.6 + the harmony doubled one
  octave up at 0.45 on the integer synth (the octave double keeps the
  harmony audible on the small speaker — a plain close-interval harmony
  gets masked into one thicker tone); per-note length = captured duration
  clamped to 200..900 ms plus an 80 ms gap; REVIEW shows the transcription
  + key before playing
- < 2 confirmed notes -> "TOO SHORT" -> OK retries the capture

### 3.4 Dictation mode (v1.4)

- Same idea as DUET, reversed: the device plays a short melody; the user
  sings it back; the sung-back phrase is graded note-by-note against the
  target (see 3.1 for the shared NVS/pet economy)
- Session: 10 melodies at the dictation level (dlvl, starts at 1, kept
  across sessions like the other per-mode levels); 3 notes at LV1, 4 at
  LV2, 5 at LV3; level 1 range C4-G4 with a C-major triad as the final
  note (D4-A5 range and wider leaps at higher levels); no two adjacent
  notes repeat
- Five states: READY (melody shown) -> LISTEN (playback, pet hops once per
  note) -> ECHO (OK starts the capture, UP replays) -> SING (capture, same
  chain as DUET, 4 s cap: once the expected note count is confirmed 0.8 s of
  silence ends it; before that only a 1.6 s pause ends it, so the singer can
  think between notes) -> GRADE (verdict + XP) -> next melody or RESULT
  after 10. Level 1 plays slower (560 ms per note vs 420 / 360) so a 3-note
  melody is easy to hold in memory
- Grading [PURE ear_dictation.c]: the whole phrase is octave-folded, the
  first sung note decides the fold direction (singing an octave up or down
  is accepted; a mid-phrase octave slip still marks the slipped notes
  wrong). Within the fold, pitch tolerance tightens with the level:
  +-90 cents (LV1 EASY), +-70 cents (LV2 NORMAL), +-50 cents (LV3 STRICT)
  - LV1 is wider than the transcriber's own +-70-cent vibrato window, so a
  beginner's wobble never costs a note; LV3 wants the sung pitch within a
  quarter tone. No window reaches a semitone, so singing a different note is
  always wrong however easy the level. Positions are matched in order, and up to
  2 sung notes per position may be skipped as EXTRA, so singing one note
  twice does not shift the rest of the phrase out of alignment; a target
  note with no match is MISS
- Rewards: perfect (all target notes OK, no extras) +2 XP; otherwise all
  target notes OK +1 XP (correct melody); half or more of the target notes
  OK +1 XP (partial credit - singing half the melody right still teaches
  the pet something); below that no XP. Too short (< 2 notes) -> retry the
  capture. Session end applies the same auto level adjust as quiz/sing
- Keys: OK advances the state; UP replays the melody at ECHO; OK long
  quits the session (earned XP stays); the RESULT totals row shows the
  lifetime count of melodies sung back correctly

### 3.5 VS Battle mode (v1.7)

- One device, two players: 10 interval questions alternate P1/P2 (P1
  opens) at the current interval level; the header shows whose turn it is
  plus the running score ("Q 4/10 P2 3:2", gold)
- Every correct answer feeds the shared pet +1 XP either way; a wrong
  answer replays the correct answer (teaching, same as solo quiz)
- No perfect bonus and no auto level adjust in VS: levels stay
  solo-driven; the lifetime combo best is a solo stat
- End: verdict page ("P1 WINS!" / "P2 WINS!" / "DRAW!") + final score
  + XP gained; OK returns HOME; OK long quits mid-match (earned XP stays)
- Scoring [PURE ear_vs.c]: turn = question index parity; recording past
  the end of the match is ignored (no score or index corruption)

### 3.6 Rhythm mode (v1.8)

- One 4/4 bar of sixteenth slots played twice: bar 1 = four count-in
  ticks, bar 2 = the pattern's onsets as accent clicks over soft
  quarter-note backing ticks; the player taps the bar back on OK during
  bar 2
- Generation [PURE ear_rhythm.c]: L1 quarter positions only (3-4
  onsets), L2 adds eighth offbeats (4-6), L3 any sixteenth for
  syncopation (5-8); the downbeat is always an onset so the tapper has
  an anchor
- Grading [PURE]: each onset matches the earliest unused tap inside a
  tolerance window (beat/3 clamped to 120-220 ms); unmatched taps are
  extras. >= 2/3 onsets hit = +1 XP; every onset hit with no extras =
  +2 XP total (perfect)
- Session: 10 patterns, auto level adjust on rlvl; beat per level
  700/600/500 ms; UP long replays the same pattern; OK long quits
  (earned XP stays)
- Live tap feedback: each OK tap immediately shows a verdict glyph with
  the same matching order as the final grade - check (green) on the
  beat, left chevron (gold) early, right chevron (red) late
- Timing: the worker posts PLAY_START at the pattern-bar start (after
  the count-in), taps are timestamped from it, and PLAY_DONE lands
  exactly at the tap-bar end, which triggers grading

### 3.7 Sightsing mode (v1.8)

- The melody appears on screen as note names; the device plays only the
  starting note (UP long replays it), then the player sings the whole
  phrase at their own tempo - reading replaces listening
- Generation and grading reuse the dictation chain verbatim (same
  levels/tolerances/octave folding/partial credit); the level is its
  own (vlvl); XP identical to dictation; the lifetime melodies counter
  counts sightsing melodies too
- States: READY (melody shown) -> STARTNOTE -> WAIT (OK starts the
  capture, UP long re-plays the note) -> SING -> GRADE -> next, 10
  melodies per session

### 3.8 REVIEW mistake trainer (v2.0)

- The home REVIEW card starts a 10-question quiz driven by the persisted
  miss book (blob "km") instead of the level tables: answers draw
  miss-weighted across intervals, chords, scales and cadences (v2.2 covers
  all 28 kinds), on the same QUIZ screen and keys as solo practice
- Distractors are category-matched (v2.2): intervals and chords keep the
  existing rules and order; scale/cadence distractors are 3 distinct kinds
  drawn at random from the same-category pool (6 scales, 4 cadences),
  shuffled once 4 options are filled; review scale questions pick a random
  direction and review playback runs at fixed level 2 (a 4-chord
  progression for cadences)
- A correct answer graduates the kind (miss count -1, floor 0); a wrong
  one re-enters it (+1). An empty book opens an ALL CLEAR screen instead
- Review sessions skip the auto level adjust (the book itself drives the
  practice); the perfect-run bonus still applies

### 3.9 PLAY mode: pet interactions (v2.1)

- A dedicated PLAY screen: OK (or DOWN) pets the buddy (+10 joy, happy
  frame for 0.7 s, chirp cue); UP feeds a treat (+20 joy, eat frame for
  0.9 s, sparkle cue) when the bank is not empty, otherwise the reaction
  line says NO TREATS; OK long returns HOME
- Mood [PURE ear_pet.c]: session-scoped joy 0..100 held in RAM only
  (without an RTC a persisted mood would age wrongly across power
  cycles); correct quiz answers +5, wrong -6, interactions as above;
  past 30 s without any event joy decays 1 per 2 s. Bands: <20 SLEEPY,
  <45 CONTENT, <75 HAPPY, else JOY (shown as "MOOD HAPPY" lines); a
  fresh boot starts mid-CONTENT (30)
- Treat bank: every perfect quiz run (10/10, solo or review) banks 1
  treat, capped at 9 (NVS key "tr"); feeding spends 1 and never touches
  XP - treats are a reward loop, not a grind
- Pet sprites grow to 4 frames per stage (idle / blink / happy / eat);
  the two historical frames are byte-identical and the new poses reuse
  the same anatomy and palette (2026-10-20 design-language rule)

### 3.10 STATS page (v2.1; two pages since v2.2)

- Page 1 (v2.1): stage name, XP, lifetime quiz corrects / sing passes /
  duets / melodies, best combo beside the treat bank, and the miss-book
  total with the weakest kind label (e.g. "MISS 21  m3"); the stage row
  uses the rank name (v2.2: LEGEND II-V past LEGEND)
- Page 2 ACCURACY (v2.2): one accuracy row per quiz mode (INTERVAL, CHORD,
  SCALE, CADENCE), formatted "<name> <pct>% <ok>/<tried>" (e.g.
  "INTERVAL 100% 9999/9999", no spaces around "/"), or "<name> --" when
  nothing was answered yet; the percentage rounds half up and clamps dirty
  data at 100%
- Accuracy scope (v2.2): solo quiz answers only - every question answered
  bumps tried and every correct one bumps correct per mode (interval,
  chord, scale, cadence); VS battles and review sessions never count; the
  SING row of blob "pa" stays zero and the page shows only the four rows
- UP/DOWN flips pages; hint pill "UP/DN PAGE" + "OK BACK"; OK returns HOME

### 3.11 Scale mode (v2.2)

- Hear a scale, name it: the root sits at 60..69 and the notes climb from
  the root to the octave (offsets ..., +12); a DOWN question plays the
  same list reversed (octave down back to the root); the answer is the
  scale kind itself, direction-independent; same quiz screen and keys as
  interval/chord
- Kinds and labels (6, all measured <= 92 px): MAJOR (0 2 4 5 7 9 11),
  MINOR (natural minor 0 2 3 5 7 8 10), HARM (harmonic minor
  0 2 3 5 7 8 11), P.MAJ (major pentatonic 0 2 4 7 9), P.MIN (minor
  pentatonic 0 3 5 7 10), BLUES (0 3 5 6 7 10)
- Level table (cap 3): L1 {MAJOR, MINOR} (2 options); L2 {MAJOR, MINOR,
  HARM, P.MAJ} (4); L3 all six (6); L1 plays ascending only, L2/L3 mix
  ascending/descending at random
- Playback: 300 ms per note with a 60 ms gap, through the new listen
  playback request (honors cancel; replays reuse the original parameters);
  the longest scale is 8 notes, about 2.8 s
- Scoring matches interval/chord: correct +1 XP, perfect run +3 XP and a
  treat, combo milestones, miss-book graduation, 3 mastery stars; the auto
  level adjust caps at 3

### 3.12 Cadence mode (v2.2)

- Hear a cadence progression, name it: triads on major-scale degrees with
  the tonic at 60..69; degree roots I=0 ii=2 iii=4 IV=5 V=7 vi=9; I/IV/V
  are major triads {0,4,7}, ii/iii/vi minor triads {0,3,7}; always
  ascending, no inversions
- One fixed progression per level; the last two chords are the definition
  of the cadence being tested:

| Kind | Label | L1 (3 chords) | L2 (4) | L3 (5) |
|---|---|---|---|---|
| Authentic | V-I | I V I | I IV V I | I vi IV V I |
| Plagal | IV-I | I IV I | I vi IV I | I vi ii IV I |
| Half | IV-V | I IV V | I vi IV V | I vi ii IV V |
| Deceptive | V-vi | I V vi | I IV V vi | I IV I V vi |

- Level table (cap 3): L1 {V-I, IV-I} (2 options); L2 and L3 {V-I, IV-I,
  IV-V, V-vi} (4); playback is 420 ms per chord with a 90 ms gap, the
  longest progression 5 chords, about 2.5 s; review runs at fixed level 2
  (4 chords)
- Scoring matches interval/chord (see 3.11)

## 4. Pet Economy

- Stages (cumulative XP): Egg 0 -> Hatchling 10 -> Chick 30 -> Fledgling 80
  -> Songbird 160 -> Virtuoso 320 -> Master 640 -> Legend 1280 (v1.7
  endgame: growth continues past Songbird)
- Post-LEGEND tiers (v2.2, sprites stop at LEGEND): LEGEND II 1600 ->
  LEGEND III 2000 -> LEGEND IV 2560 -> LEGEND V 3200 (final tier); a
  tier-up plays the same fanfare as a stage-up plus a sparkle burst around
  the pet; the home XP line and progress bar follow the tier table (see 5)
- XP sources: quiz correct +1 (interval/chord/scale/cadence, v2.2 modes
  under the same rule); perfect session (10/10) +3; sing PASS +2/note;
  duet performed +3 (v1.3); dictation perfect +2, fully correct +1, half or
  more of the notes correct +1 (v1.4); VS correct +1 either player (v1.7);
  rhythm >= 2/3 onsets +1, perfect bar +2 (v1.8); sightsing same as
  dictation (v1.8); combo milestones +1 XP at 5 and +2 XP at 10 (v2.0,
  solo only)
- Weakness weighting (v1.8): wrong quiz answers bump a per-kind miss
  counter (persisted as blob "km"; 28 kinds since v2.2 - the 18 originals
  (indices 0..17) plus 6 scales (18..23) and 4 cadences (24..27), earlier
  indices frozen, new kinds join the weighted draw automatically); question draws weight each option
  1 + min(miss, 15), so missed kinds come back more often without ever
  dominating (the anti-repeat rule still applies)
- Treats (v2.1): a perfect quiz run banks 1 treat (cap 9, key "tr"),
  spent on the PLAY screen for a mood boost, never for XP
- Mood (v2.1): session joy 0..100 driven by quiz answers and PLAY
  interactions, decaying when idle (see 3.9); display-only, no XP link
- Reactions: correct -> pet hop + happy blip; wrong -> head shake; evolve ->
  stage image swap + fanfare + hop x3
- XP never decreases (no-punishment principle); no dates; the v2.0
  combo milestones are per-session, not daily streaks
- NVS read failure -> treat as new pet, rebuild archive, no crash

## 5. Screens & Button Semantics (redesigned UI, not the demo shell)

HOME
- top: "EAR BUDDY" title + battery % top-right
- center: pet sprite 48x48 + XP bar (180x10) + XP text
- bottom: 14 mode cards in the fixed ear_home_t enum order (v2.2):
  INTERVAL / CHORD / SCALE / CADENCE / SING / DUET / DICTATION /
  VS BATTLE / RHYTHM / SIGHTSING / PLAY / REVIEW / STATS / SETUP - the
  four listen-then-choose families (interval/chord/scale/cadence) sit
  together at the front; UP/DOWN cycles modulo EAR_HOME_COUNT, OK enters
  (v1.3 adds DUET; v1.4 adds DICTATION; v1.7 adds VS BATTLE;
  v1.8 adds RHYTHM and SIGHTSING; v2.0 adds REVIEW; v2.1 adds PLAY and
  STATS; v2.2 adds SCALE and CADENCE); v1.10 renders the card as a 216x64
  rounded panel with a gold border, v2.2 gives every mode its own theme
  color (card border matches that mode's quiz header); the card holds the
  mode name and its stars
- mastery star row inside the mode card (v1.9, repositioned v1.10): one
  lit pip per level
  reached; slot count follows the mode's level ceiling (interval/chord 5;
  scale/cadence 3, v2.2; other leveled modes 3; DUET/VS/PLAY/REVIEW/
  STATS/SETUP show no
  stars)
- XP line and progress bar (v2.2): the bar spans the current stage/tier
  floor to the next floor and animates on XP change; the XP line format
  follows the tier table - below 1280 "XP 320  next 320" (unchanged from
  v1.x), 1280..1599 "XP 1300  LEGEND II 1600", 1600..1999
  "XP 1750  LEGEND III 2000", 2000..2559 "XP 2100  LEGEND IV 2560",
  2560..3199 "XP 2600  LEGEND V 3200", 3200 and above
  "XP 5000  LEGEND V MAX" (the name is followed by the next rank and its
  floor)
- Home FX (v2.2): a star field confined to six blank zones (top-left
  x4..48/y6..32; left of the pet x8..88/y60..118; right of the pet
  x152..232/y60..118; left of the progress bar x6..24/y128..166; right of
  the progress bar x216..234/y128..166; between the XP row and the mode
  cards x8..232/y170..182, 1 px stars only) - the pet sprite is 48x48
  opaque with a baked-in background color and no star may sit behind the
  sprite or text; the home background stays a solid dark blue; 14..24
  stars, deterministic layout (two calls agree), star centers >= 12 px
  apart, at most 6 size-3 stars, and only size-3 stars twinkle (periods
  1.8..3.2 s, all different); the pet blinks while idle (about 150 ms
  every 2.4..4.8 s); a tier-up (LEGEND II onward) plays the same fanfare
  as a stage-up plus a sparkle burst around the pet. ear_fx_stop() runs
  before any screen change; no FX callback may run after it
- UP/DOWN click: switch mode card; OK click: enter mode; OK long: nothing

QUIZ (solo, VS, SCALE and CADENCE)
- header "Q 3/10 LV2"; VS header "Q 4/10 P2 3:2" (gold, v1.7); status
  "LISTEN..." during playback, then "UPL REPLAY" once playback ends
  without an answer (v1.10; the question used to play exactly once with
  no on-screen way back)
- options grid: 2 / 4 / 6 cells (100x44 each, rounded corners v1.10;
  since v2.2 the row follows the option count - 2 options row 0, 4 options
  row 1, 6 options row 2, not the level), cursor highlight = cyan border +
  filled cell (v1.10)
- question level comes from ilvl/clvl/sclvl/cdlvl per mode; level_max is
  per mode (interval/chord 5, scale/cadence 3); playback is per category:
  interval/chord keep the existing path, scale/cadence use the new listen
  playback (review runs at fixed level 2)
- a correct answer fires sparkle bursts on both sides of the status line
  (gold on a 10 streak, v2.2)
- footer hint pill "UPL REPLAY  OK CONFIRM / OKL QUIT" (Montserrat 14,
  pill v1.10)
- UP long: replay question; OK long: quit session (earned XP stays);
  combo >= 3 shown in header
- wrong answer: the wrong cue, then the whole question replays once (teach);
  the next question loads only after that replay ends (v2.2 - it used to
  load right after the cue, while the replay was still playing)
- answering or quitting cuts any playback still running and drops the
  queued ones (v2.2: ear_audio_stop_all), so no question keeps sounding
  on HOME after a quit

SING
- "SING: E4" big; horizontal cents scale -94..+94 with moving marker;
  hold progress bar; "OK START - UP REPLAY" hint
- OK starts 3 s attempt; live marker; PASS -> "+2 XP" flash -> next note
- 3 fails -> device plays target (show answer) -> next note

DUET (v1.3, five states)
- READY: "DUET" + stage harmony hint (UNISON / 3RD / 6TH / VOICE-LEAD);
  OK starts the capture round
- LISTEN: live note count + running note names; capture auto-ends (see
  3.3); OK long cancels back to READY
- REVIEW: transcription (up to 12 note names) + inferred key ("C maj");
  OK = play the duet, UP = re-sing the phrase
- PLAY: melody + harmony play; the pet hops once per note (frame swap);
  ends -> DONE
- DONE: "+3 XP" + key recap + lifetime duet count; OK -> next round

DICTATION (v1.4, five states)
- READY: "DICTATION" + "MELODY 1/10 LV1 EASY" + the melody as note names;
  OK plays it
- LISTEN: playback (560/420/360 ms per note by level); the pet hops once
  per note; ends -> ECHO
- ECHO: melody stays on screen as the target; "OK SING UP REPLAY OKL EXIT"
- SING: live note count + running note name; transcription auto-ends
- GRADE: "PERFECT! +2 XP" / "RIGHT! +1 XP" / "CLOSE 2/3 +1 XP" /
  "WRONG 1/3" + the sung-back notes (green/red) beside the target; OK ->
  next melody, after 10 -> RESULT

RESULT (after 10 quiz questions / VS match)
- "SCORE 8/10" + "+9 XP" + pet hop anim; OK -> HOME
- VS verdict (v1.7): "P1 WINS!" / "P2 WINS!" / "DRAW!" + "P1 6 : 4 P2" + XP

SETUP
- rows: VOLUME (UP/DOWN +/-10, OK save+back); RESET PROGRESS (OK long ->
  full-screen confirm page: a second hold within 5 s resets and returns
  HOME, any key cancels; page added v1.5); the reset also puts sclvl/cdlvl
  back to 1 and clears the accuracy table (v2.2)
- battery top-right

PLAY (v2.1)
- pet sprite + "MOOD <band>" and "TREATS n" lines plus a transient gold
  reaction line ("*CHIRP*" / "*MUNCH*" / "NO TREATS"); hint pill
  "OK PET  UP FEED / OKL BACK"; keys and rules in 3.9

STATS (v2.1; two pages since v2.2)
- page 1: eight centered lifetime rows; page 2: four ACCURACY rows
  (see 3.10); UP/DOWN flips pages; hint pill "UP/DN PAGE" + "OK BACK";
  OK returns HOME

Global: every screen ends in a 232x52 rounded hint pill (C_CARD fill,
  C_PILL_BR border) holding one or two centered Montserrat-14 lines; each
  line is capped at 204 px by tests/test_hint_budget.py, which freezes the
  font advance table (v1.10). 10 s idle -> backlight 30%; any key -> 100%.
Implemented in ear_ui.

## 6. Button Map (uniform)

| Input | HOME | QUIZ | SING | DUET | DICTATION | RESULT | SETUP | PLAY | STATS |
|---|---|---|---|---|---|---|---|---|---|
| UP/DOWN click | switch card | move cursor | UP=replay | UP=re-sing | UP=replay melody | - | select/adjust | UP=feed, DOWN=pet | flip page |
| OK click | enter mode | confirm answer | start attempt | start/confirm/play-next | listen/sing/next | to HOME | save+back | pet the buddy | to HOME |
| OK long | - | quit session | quit | quit | quit session | - | RESET row: open confirm page | back to HOME | - |
| UP long | - | replay audio | - | - | - | - | - | - | - |

SCALE and CADENCE (v2.2) share the QUIZ column; STATS UP/DOWN flips
between its two pages (v2.2).

OK-long quit never revokes earned XP (XP booked + NVS-written at the moment
of each correct answer / PASS).

## 7. Data & Persistence

NVS namespace earbuddy: xp u32; ilvl/clvl u8 (1-5, v1.9), slvl u8 (1-3);
  vol u8 (0-100);
answered u32; sing_pass u32; best_combo u8 (lifetime stats, v1.2);
duets u32 key "du" (lifetime duets, v1.3 — old records default to 0);
dlvl u8 (dictation level 1-3) key "dl" + melodies u32 key "mel"
(lifetime melodies with every target note OK - partial credit earns XP but
  does not count here; both v1.4 — old records default to 1 / 0);
rlvl u8 key "rl" + vlvl u8 key "vl" (rhythm/sightsing levels, v1.8);
treats u32 key "tr" (v2.1: perfect-run treat bank, cap 9; old records
default to 0);
sclvl u8 key "scl" + cdlvl u8 key "cdl" (scale/cadence levels 1-3, v2.2;
missing keys default to 1, out-of-range values clamp to 1..3);
accuracy u32[EAR_MODE_COUNT][2] blob "pa" (v2.2: two u32 per mode,
[answered, correct], solo quiz answers only, the SING row stays zero;
missing/zero-length/size-not-multiple-of-8 blobs read as all zero, a
short blob takes the prefix and zero-fills the rest, and a blob longer
than this build's array is rejected whole, leaving the field all zero -
the length passed to nvs_get_blob is clamped to sizeof first);
kind_miss u32[EAR_KIND_COUNT] blob "km" (per-kind wrong answers feeding
the weighted quiz draw, v1.8; EAR_KIND_COUNT = 28 since v2.2 - the 18
original kinds (indices 0..17) plus 6 scales (18..23) and 4 cadences
(24..27), earlier indices frozen; old 72-byte blobs migrate as a prefix
with the new kinds starting at 0, a blob longer than this build's array
is rejected whole and the mistake book stays all zero).
Read failure -> defaults (new pet). Write on XP change (1-2x per session,
NVS wear is a non-issue) and on settings change. Write failure -> log only.

## 8. Technical Architecture

main/
  main.c            - app_main: bsp init -> ear boot ("EAR BUDDY ready"
                      prefix unchanged + app version + save summary
                      xp/ilvl/clvl/scl/cdl/miss, summary since v2.2) ->
                      input dispatch task
  ear_game.h        - shared types/constants (XP rules, stage thresholds,
                      note table C4-A4, level option tables, home card enum
                      ear_home_t (v2.2), colors)
  ear_model.c/h     - [PURE] question gen / grading / level adjust / session
                      (v2.2: scale/cadence questions, category-matched
                      review distractors)
  ear_seq.c/h       - [PURE] scale/cadence playback plans (step lists,
                      per-step length and gap, v2.2)
  ear_pet.c/h       - [PURE] XP->stage mapping / mood state / treat bank
                      (v2.1) / progress helpers / LEGEND II-V tiers and the
                      home XP line (v2.2)
  ear_stats.c/h     - [PURE] STATS accuracy row formatting (v2.2)
  ear_pitch.c/h     - [PURE] autocorrelation f0 + interpolation + conf +
                      cents + note-name helper
  ear_duet.c/h      - [PURE] phrase segmentation / key inference /
                      stage-gated harmony line (v1.3)
  ear_dictation.c/h - [PURE] melody gen + octave-folded, per-level
                       tolerance grading (v1.4)
  ear_vs.c/h        - [PURE] VS battle turn/scoring/verdict (v1.7)
  ear_rhythm.c/h    - [PURE] rhythm pattern gen + tap grading (v1.8)
  ear_tone.c/h      - [PURE] additive synth into int16 buffer (C4-A4 table);
                      notes below C4 lifted up to +8 dB and given more of
                      their 2f/3f partials so the low end of dictation
                      melodies is audible (v2.2)
  ear_store.c/h     - NVS load/save (namespace earbuddy)
  ear_audio.c/h     - audio worker task: play queue + mic->pitch->event queue
                      (v2.2 adds the listen playback request)
  ear_fx_layout.c/h - [PURE] home star-field layout (v2.2)
  ear_fx.c/h        - LVGL FX: star field / sparkles / pet blink / unified
                      stop (v2.2)
  ear_ui.c/h        - home + quiz + pitch-flow + result + setup + play +
                      two STATS pages + backlight idle manager
  ear_assets.c/h    - pet sprites 8 stages x 4 frames (idle/blink/happy/
                      eat, v2.1), 48x48 RGB565 descriptors (generated)
tools/gen_pet_assets.py - pixel-art generator (code-drawn egg/chick/bird ->
                      RGB565 C arrays)
tests/test_ear_model.c   - question uniqueness/grading/level boundaries
tests/test_ear_seq.c     - scale note lists / cadence progressions / timing
                       invariants (v2.2)
tests/test_ear_pet.c     - thresholds/XP monotonic/perfect bonus + mood
                       bands/decay cadence/treat cap + feed (v2.1) /
                       post-LEGEND tiers and XP line formats (v2.2)
tests/test_ear_stats.c   - accuracy row formats/rounding/clamping (v2.2)
tests/test_ear_fx_layout.c - star zone boundaries/determinism (v2.2)
tests/test_ear_fx.c      - FX lifecycle vs. the fake LVGL stubs: screen
                       deleted without stop, repeated stop, star-field
                       rebuild, pet image delete (v2.2)
tests/test_ear_store.c   - NVS round trip/old-save migration/clamping (v2.2)
tests/test_ear_pitch.c   - synthetic sine PCMs -> detected pitch within tol
tests/test_ear_dictation.c - level shapes/no repeats/octave-fold grading,
                       per-level tolerance, no-shift extras, partial credit
tests/test_ear_vs.c     - turn alternation/scoring/verdict/clamping (v1.7)
tests/test_ear_rhythm.c - pattern invariants/slot math/tap windows (v1.8)
tests/test_hint_budget.py / tests/test_ear_labels.py /
tests/test_ear_text_width.py / tests/lv_font_width.py
                       - pixel-width budgets against the bundled fonts

[PURE] modules: zero IDF/LVGL deps; must compile clean with
gcc -std=c11 -Wall -Wextra -Werror. Registered in tools/validate.sh
(funbox precedent: validate.sh may be edited on feature branches).

## 9. Risks

| Risk | Mitigation |
|---|---|
| Longer per-question playback (v2.2) | the longest scale runs about 2.8 s, a level-3 cadence about 2.5 s; playback queues on the single audio worker so the UI never blocks, and replay/quit cancel it at once |
| Star-field redraw cost (v2.2) | at most 24 stars, plain solid rectangles/circles with no borders or shadows; checked on device 2026-12-15: about 25 screen changes in one recorded session without a hang or a panic, and idle time on HOME still ends in the normal deep sleep |
| Melodies sound quiet (dictation; device 2026-12-15) | dictation notes are short (360-560 ms) next to the 650 ms quiz tones and the 950 ms SING target, so they play at amp 1.2 instead of 0.9 (sightsing only plays its start note through the SING target path and is unchanged); levels 2-3 also go down to G3 / C3, which the small speaker reproduces weakly, so notes below C4 are lifted by up to +8 dB (2.5x) and move a little of the fundamental into the 2f/3f partials - deliberately gentle, because a stronger tilt let the lowest notes pass for the octave above (review), and a first +6 dB lift alone was judged too little on device; one voice never exceeds a gain of 26000 and before any mix the gains are capped at a sum of 23000 (peak about 29k), with only the lifted notes giving way, so quiz tones at C4 and above never change and the saturating mix is never reached (pinned by the tone host test); loudness and the octave of the lowest notes judged by ear on device 2026-12-15 and accepted |
| Animation and timer lifecycle (v2.2) | hard ear_fx_stop() rules: every FX object clears its module record on LV_EVENT_DELETE, no FX callback may run after stop, repeated stops are safe; acceptance includes 20 home round-trips and 20 quiz entries without a hang (passed on device 2026-12-15: no panic in the serial recording of the soak) |
| Old-save migration (v2.2) | "km" old 72-byte blobs read as a prefix, "scl"/"cdl" default to 1 and clamp to 1..3, "pa" missing/short blobs zero-fill and a blob longer than this build's array is rejected whole, leaving the field all zero (read lengths are clamped to sizeof first, so nothing overflows); pinned by host tests and re-verified on device 2026-12-15 with a v2.1 save image (boot summary xp=300 ilvl=3 clvl=2 scl=1 cdl=1 miss=9) |
| Flashing older firmware over a v2.2 save | one answered question makes v2.2 write the 112-byte "km" blob; v2.1 and older copy that whole blob into their 72-byte array and overwrite adjacent memory (the old code does not clamp the read length). The README and release notes say it plainly: once a v2.2 save exists, stay on v2.2 or newer; v2.2 itself clamps before reading, so flashing v2.2 over an older save is unaffected |
| Chinese UI deferred (planned v2.3) | it means rewriting every string and redoing every layout budget (the 204 px hint-pill and 92 px option-cell budgets are frozen against the English fonts); doing it beside new features would conflict, so it gets its own v2.3 pass |
| No RTC -> no date features | same cut as pomodoro PRD; NTP/RTC later |
| LVGL 9.5 API drift | code against managed_components lvgl 9.5.0 headers |

### Device verification record

- v2.1: the image flashed on device at 2026-11-19 00:03 was the published
  release image itself (EAR-2.1-e6cffe1.bin, byte-identical to the full.bin
  in the build archive); the boot log showed app version e6cffe1 and a
  clean "EAR BUDDY ready" line with no errors. Earlier versions have no
  reliable on-device record.
- v2.2: device test on 2026-12-15 (ESP32-C3 board, serial log recorded).
  The rounds used development builds of the final source tree (app version
  `14e5983-dirty`; the last build is 916,640 bytes with zero warnings)
  flashed together with prepared NVS images: `fresh` (home FX, 14 cards,
  mode accents, SCALE/CADENCE at level 1, sparkles, two-page STATS, ALL
  CLEAR), a v2.1 save with a 72-byte mistake book (migration: `xp=300
  ilvl=3 clvl=2 scl=1 cdl=1 miss=9`), `near-legend` at 1279 XP (evolution
  to LEGEND at 1280), `tier-edge` at 1599 XP (LEGEND II) and a `maxed`
  save for the soak. Defects found by the test and fixed: a stray 0 in the
  quiz and REVIEW headers (a formatting bug since v2.0), an empty footnote
  label on STATS page 2, a crash on the first seventh chord at CHORD level
  5 (the fourth voice was written past a three-voice array; a bug since
  v1.9, fixed with four voices, a clamp and host tests), and quiet
  dictation playback (louder melody notes plus the low-register lift
  above). The serial recording of the last rounds holds a full CHORD
  level-5 session with ten wrong answers and their replays and about 25
  screen changes, including quitting during playback, with no panic. Free
  heap at HOME is about 200.9 KB at boot and settles about 8 KB lower
  after the first uses of SING, SIGHTSING, RHYTHM and DICTATION (one-time
  allocations; repeated entries in the soak did not lower it further).
  Release: submitted as community revision 8591 on 2026-12-15 and
  approved the same day (machine review). The submitted image
  `EAR-2.2-183ab3b.bin` (982,176 bytes, the merged image, byte-identical
  to the full.bin of the release build archive) was flashed on device on
  2026-12-15 (23:29 local time) as a segmented flash (bootloader,
  partition table and application at their own addresses, so the save
  was kept); the boot log showed app version 183ab3b, a clean
  "EAR BUDDY ready (183ab3b)" line and no errors.

## 10. AI Default Decisions (for user review tomorrow)

| Decision | Value | Rationale |
|---|---|---|
| UI language | English | no lv_font_conv/node env tonight |
| Timbre | synthesized | no licensed samples; params centralized |
| Range | C4-A4 | tiny-speaker friendly + standard ear-training range |
| Wrong answers | no penalty | no-punishment principle |
| Stage thresholds | 10/30/80/160 XP (v1.7 endgame +320/640/1280) | ~2-3 weeks daily practice to Songbird; virtuoso ranks keep long-term practice paying |
| Sing tolerance | +/-80/55/35 cents | v1.1: 65/45/30 (itself raised from 50) still stalled beginners; loosened one notch after the octave fix |
| 3 fails -> show answer | yes | avoid stuck states |
| OK-long quit keeps XP | yes | no-punishment principle |
| Idle backlight 30% after 10 s | yes | repo power convention |
| RESET = two OK holds within 5 s, second on a full-screen confirm page | v1.2/v1.5 | one accidental 500 ms hold wiped a pet on device 2026-10-11 |
| Down/harmonic unlock levels | L1 up; L2 +down; L3 +harmonic | teaching order: build the ascending reference first, then direction sensitivity |
| Treat rule | 1 per perfect quiz run, cap 9, feeding gives no XP | a mastery-tied reward loop, not a grind |
| Mood scope | session RAM, decays past 30 s idle | no RTC: a stored mood would age wrongly across boots |
| PLAY keys | OK/DOWN pet, UP feed, OK long back | all three keys act; the pill documents every binding |

## 11. Delivery Report Format

Build / Host tests / Device tests / Unverified reported separately.
Flashing + on-device acceptance tomorrow with user consent. Tonight =
code + PRD + host tests + firmware build only.
