<p align="right">
  <a href="README.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# EAR BUDDY

EAR BUDDY turns FoloToy AI Passport into a pocket ear-training pet: it plays
intervals, chords, scales and chord progressions, you answer by ear or sing
back, and every correct answer feeds a little bird that grows from an egg to
a songbird - and keeps ranking up past Legend. Fully offline: no network, no
account; progress autosaves, and everything runs on three buttons.

## Main features

- **Four quiz families**: intervals and chords across five levels
  (descending questions from level 2, both-notes-at-once harmonic listening
  from level 3, wide intervals and inverted chords at the top); scales
  across three levels (major, natural and harmonic minor, major and minor
  pentatonic, blues); cadences across three levels - hear a short chord
  progression and tell authentic V-I from plagal IV-I, half IV-V and
  deceptive V-vi, with the last two chords always defining the answer.
- **Wrong answers teach**: the right answer is highlighted and replayed,
  missed kinds come back more often, and the REVIEW trainer quizzes only
  what you got wrong - answer right and the kind graduates from the book.
- **Sing**: SING scores your voice in real time (any octave counts) and
  demonstrates the note after three misses; DUET sings your phrase back
  with a harmony line that deepens as the pet grows; DICTATION and
  SIGHTSING grade you note by note with partial credit. Dictation melodies
  play a little louder than the quiz tones, with an extra lift for the low
  notes the small speaker renders weakly.
- **Play together**: VS BATTLE passes the device between two players for
  ten questions; RHYTHM has you tap a bar back with an instant verdict on
  every tap.
- **A pet to raise**: pet it and feed it treats earned by perfect rounds,
  and watch its four-band mood; the STATS pages sum up the lifetime
  counters and the per-mode accuracy of your solo quiz answers.
- **Growth that keeps paying**: eight pet stages from Egg to Legend, then
  the LEGEND II-V tiers (1600/2000/2560/3200 XP); the home XP line and
  progress bar always show the next rank and how far it is.
- **A home screen that moves**: a star field tucked into the blank corners,
  a pet that blinks, sparkles when you answer right (gold on a 10 streak),
  an animated XP bar and one theme color per mode.
- Battery percentage top-right (the cell voltage shows on the SETUP page);
  the backlight dims after 10 s idle.

## Get it

- Community listing: <https://ai-passport.folotoy.cn/plays/?slug=ear-buddy>
- Source: `arthas276/ai-passport`, branch `feature/ear-buddy`
  (<https://github.com/arthas276/ai-passport/tree/feature/ear-buddy>).

## Product requirements

Behavior details and the full feature contract live in
[`docs/PRD_EAR_BUDDY.md`](docs/PRD_EAR_BUDDY.md) (Simplified Chinese:
[`docs/PRD_EAR_BUDDY.zh_CN.md`](docs/PRD_EAR_BUDDY.zh_CN.md)).

## Compatibility

- Data saved by v2.1 migrates automatically: levels, XP and the mistake
  book stay intact, the new scale/cadence levels start at 1 and the
  accuracy page starts empty.
- Once v2.2 has saved progress (a single answered question is enough - it
  writes the 112-byte mistake book), do not flash v2.1 or older firmware:
  those versions copy that longer blob into their 72-byte array and
  overwrite adjacent memory. Stay on v2.2 or newer; flashing v2.2 over an
  older save is unaffected.
- When stored data cannot be read, the app treats the device as a new pet
  and rebuilds the archive instead of crashing.
- Upgrade with care: writing a merged image whole from `0x0` can reset the
  NVS region, so the pet and progress on a used device may be wiped; a
  segmented flash (bootloader, partition table and application written at
  their own addresses, for example `idf.py flash`) preserves stored data.

## Release

- Latest published release: v2.1 (community revision 6065, approved
  2026-11-18).
- This branch carries the v2.2 work (SCALE and CADENCE listening modes, the
  animated home screen, the accuracy page, the post-LEGEND tiers and the
  louder dictation playback); it passed the device test on 2026-12-15 (see
  the verification record in the PRD) and the community release is in
  preparation.
