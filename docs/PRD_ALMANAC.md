<p align="right">
  <a href="PRD_ALMANAC.zh_CN.md">简体中文</a> · <strong>English</strong>
</p>

# ALMANAC v1.2 — IT Almanac: Product Requirements

A pocket almanac for people who run servers, machine rooms and networks. It keeps the traditional
day sheet — lunar date, solar terms, sexagenary pillars, the twelve day officers, the two taboo
lines per day, hour fortune, auspicious directions — and prints an IT-flavoured layer on top: what
is encouraged and what is avoided on a day of rack work, cabling, patching and tickets, a lucky
protocol, port, tool, colour and number, a five-line fortune sheet, and a lucky-date search.

The device is offline and has no battery-backed clock: the app asks for the date once, keeps it
across deep sleep, and asks again after a power loss.

## What v1.2 changes

- Word bank: 72 new entries, six per face and side, plus one avoided entry dropped (the ones
  after it move up): 156 encouraged and 155 avoided items.
- Rotation: inside a face the entries now rotate in order. A face moves to its next entry every
  other day, so every entry returns every 52 days (50 for the 25-item list). Before, one entry
  showed on three alternate days in a row, and a face whose count was a multiple of three never
  reached two thirds of its entries.
- Keys: fast repeated presses of UP/DOWN no longer skip a step. The shared button driver folds a
  quick second press into a double click; each key now keeps a press chain (`main/almanac_keys.h`)
  that replays that press as a click. A long press still does not change the date.
- Robustness: a day outside the supported range is clamped to its first or last day
  (1900-01-31, 2100-12-31) by the calendar and by the picks.
- Freshness: `tools/validate.sh --static` checks that the generated content table matches the
  copy deck (needs node).
- Interface: the encouraged and avoided blocks on the today card keep their place and size (sized
  for three lines each, text at the top), so flipping the date no longer makes them jump.

The literal on-screen strings are Chinese; `PRD_ALMANAC.zh_CN.md` is the authority for them and
for the copy deck they come from. This file describes the behaviour in English.

## Scope

- Target: FoloToy AI Passport (ESP32-C3, 8 MB flash, 240×320 ST7789, three keys).
- One screen, one job: a day sheet you walk page by page, plus a menu for the date.
- Everything on screen is deterministic: the same day yields the same sheet on every device.
- No network, no Bluetooth, no audio. The app is a reference you glance at.

## Screens

Every screen shows a centred title (20 px), the battery state at the top right (Montserrat 14),
content in the middle band (y 38–262), and a two-row hint pill at the bottom (y 268–312). Every
screen names both hint rows, so no gesture is hidden.

| Screen | Content | Hint row 1 | Hint row 2 |
| --- | --- | --- | --- |
| Today | date and weekday, sexagenary pillars, lunar date, officer seal, day god, encouraged / avoided lists | change day · details | hold: menu |
| Detail | clash and direction with a gloss, two taboo lines, day god with its line | change day · next page | hold: menu |
| Hours | twelve double-hours in a 4×3 grid with lucky / unlucky marks, plus the two lists | change day · next page | hold: menu |
| Directions | four auspicious directions with an IT reading; lucky protocol, port, tool, colour and number | change day · next page | hold: menu |
| Fortune | five categories, each a star bar and one line | change day · next page | hold: menu |
| Menu | calibrate to today / back to today / lucky date / help / about | choose · confirm | hold: back |
| Lucky date | twelve matters; the search lists up to three dates in the next 30 days | choose matter · confirm | hold: menu |
| Result | the chosen matter and its lucky dates with their officers | re-choose | hold: menu |
| Date setup | year, then month, then day wheel (Montserrat 48 digits) | choose · confirm | hold: cancel |
| Confirm | the chosen date and "count from today" | confirm | hold: cancel |
| Help / About | the how-to text, the app's provenance and disclaimer | back | hold: menu |

The four day pages form a ring: today → detail → hours → directions → fortune → today. The date
is free to move with up and down; a day other than today is tagged as roaming to the right of the date.

## Keys

| Key | Click | Long press |
| --- | --- | --- |
| Up / Down | move the date by a day; move a selection in menu, matter list and date wheel | — |
| OK | next page; confirm a selection; advance the date wheel | open the menu; leave the menu; cancel an edit |

Nothing else is bound. Every press of UP/DOWN is one step, however fast they come; holding UP/DOWN
does not change the date.

## Traditional layer

- Lunar calendar with leap months, 1900-01-31 … 2100-12-31, generated from an audited year table.
- Sexagenary pillars: the year pillar changes at the spring festival, the month pillar at each of
  the twelve solar terms with its stem from the spring-festival year, the day pillar from the
  Julian day number.
- The twelve day officers (build, remove, full, balance, settle, hold, break, danger, success,
  receive, open, close) from the day branch against the month branch; the clash (animal), the
  direction and the day god follow the same tables as the hour god, so a lucky hour and a lucky
  day never disagree.
- The two taboo lines per day, one per day stem and one per day branch.
- Four auspicious directions (wealth, joy, fortune, noble helper) by day stem; fortune and noble
  helper in the classical (xie-ji) reading, not the alternate mnemonic reading.

## Picks and rules

- The encouraged list draws three items from 156 and the avoided list from 155, across six
  faces (machine room, servers, network, data and security, tickets and people, cloud and
  virtualisation): 26 per face, except 25 avoided items for tickets and people.
- Rotation: with d the Julian day number, the k-th encouraged item (k = 0, 1, 2) comes from face
  (d + 2k) mod 6 and the k-th avoided item from face (d + 1 + 2k) mod 6; inside a face the item is
  ⌊d/2⌋ mod N with N the face's item count on that side. A face therefore shows one item every
  other day, in order, and each of its items returns every 2N days; faces may hold different counts.
- Seeded by the day number, so a day always draws the same items. A mutex table keeps
  contradictory pairs off the same card; a suppressed encouraged item is replaced, not dropped.
- Fortune categories: servers, network, backup, overtime, leaving on time — one to five stars.
- Lucky date search: within 30 days after today, a day qualifies when its officer is lucky for
  the matter, not avoided for it, and no taboo line of that day suppresses it.

## Date and clock

- Times are China Standard Time (UTC+8); the device never sets a time zone.
- On first run, or when the system clock is outside 2020–2100, the app opens the date wheel. It
  offers the last confirmed day when one is stored, otherwise the firmware's build day
  (`__DATE__`), and falls back to 2026-01-01 when neither is usable. The wheel can be
  cancelled back to the today card, which shows the day the wheel was left on. Until a date is
  confirmed, the card shows a reminder in place
  of its date line - the lost-date banner when a day was stored and the clock is gone, the setup
  title when no date was ever set. "Calibrate to today" in the menu then sets the date as well.
- Confirming sets the system clock to that date, keeping the current time of day (noon on a first
  run), and stores the day in NVS.
- The system clock survives deep sleep, so the sheet is still right after a wake press.
- While the device is awake, today rolls over at midnight.

## Power

- Backlight 55 %, dimmed to 8 % after 12 s idle, deep sleep after 60 s.
- Any key press resets the idle timer.
- Deep sleep arms the key GPIO as a low-level wake source and suspends the display, audio, I2C
  and battery gauge in the order the BSP requires; sleep is entered from a worker task, never
  from the LVGL task.

## Rendering and fonts

- Family night-navy base (`#1B263B` background, `#24344D` panels, `#3A4C6E` outlines, `#8D99AE`
  secondary text) with the almanac's cinnabar identity colour (`#E0533F`) for the seal, emphasis
  and the blocks with an unfavourable meaning.
- Every content region is an outlined card: neutral cards in the track colour, the selected row and
  the value under the wheel in the accent, the seal in cinnabar. Regions with a meaning read by
  their fill: the encouraged list, lucky hours, auspicious directions and an auspicious day type use
  the night-navy base moved 28 % toward teal `#53D3B5` (`#2B565D`); the avoided list, unlucky hours
  and an inauspicious day type use the base moved 28 % toward cinnabar (`#52333C`). Each of the two
  lists is one such block with a 22 px solid square label in night-navy type, and the two blocks
  keep their place and size.
- `main/almanac_view.c` lays each screen out as a scene — boxes first, then every line with its
  window — and `main/almanac_ui.c` only draws that scene.
- Two WenKai subsets (16 px and 20 px, 904 glyphs including ASCII) plus a 48 px subset of the
  twelve officer glyphs. Fonts are generated from the string literals of `main/almanac*.{c,h}`;
  the generator fails when a glyph is missing.
- Layout is checked from real glyph advances: `tests/test_almanac_view.c` runs every screen's scene
  over four years of days — every card inside the content band, no two cards partly overlapping,
  and every line measured against the card it is drawn into, clear of every other line and card.

## Tests

| Test | Covers |
| --- | --- |
| `tests/test_almanac_cal.c` | 573 golden calendar days, 38 golden hour rows, pillar and officer rules, range clamping |
| `tests/test_almanac_pick.c` | draw determinism, the deck's example day, the in-face rotation, the whole mutex table, eight years of days against the rule, lucky-date search |
| `tests/test_almanac_clock.c` | time conversion, lost-clock window, build-date parsing, setup default |
| `tests/test_almanac_power.c` | dim and sleep thresholds, backlight levels |
| `tests/test_almanac_view.c` | every screen's scene stays inside the screen and every line inside its card, every day of 2026–2029 |
| `tests/test_almanac_keys.c` | the UP/DOWN press chain: repeated presses, long presses, delay bands, random sequences (same reference as BREATHE) |
| `tests/test_almanac_keys_pins.py` | pins the key statements of `handle_key`, `key_task` and `keys_poll` so the wiring cannot be changed silently |

## Not planned

- No custom lucky date (the search is fixed to the twelve matters).
- No solar-term page: the terms only appear inside the month pillar.
- No lunar-date entry: the date wheel takes a solar date.
