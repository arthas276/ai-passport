<p align="right"><a href="PRD_SLANG.zh_CN.md">简体中文</a> | English</p>

# SLANG - Offline Slang Dictionary

> Status: Taken over from an external delivery bundle, maintained in this repo since 2026-10-25; v1.5 verified in an on-device trial
> Hardware: FoloToy AI Passport (ESP32-C3, 240x320 ST7789P3, 3 ADC buttons, ES8311)
> Target branch: feature/slang (from upstream main)
> PRD version: v1.5 (2026-11-30: catalog reorganised into ten categories and grown to 275 entries — 13 near-duplicate variants merged, the missing clusters filled in (initialisms, corporate jargon, programmer slang, everyday spending), the remaining categories topped up with still-common phrases too (91 additions in all), and a few 2026 phrases that several public round-ups still list; category browsing and jump-to-next-initial added; the card moved to the family night-navy palette with a gloss well and a category tag; 11 stale pinyin strings corrected and 15 older entries reworded)
> History: v1.4 (2026-11-14: catalog grown from 160 to 197 entries — 37 durable 2023–2025 additions, font subsets regenerated); v1.3 (2026-11-03: LXGW WenKai typeface; flattened single-card layout; font stride fix); v1.2 (2026-10-29: glyph baseline fix; "Night Reading" UI redesign); v1.1 (2026-10-25: takeover curation — 160 curated slang entries, letter picker lists only non-empty initials, 5-minute timer wake removed)
> Mode: written by an external program, maintained here; the entry table, navigation and layout math are pure logic and host-testable

# Offline slang dictionary

This is a small offline dictionary for the FoloToy AI Passport. 275 curated common internet slang phrases and a one-line explanation are compiled into the firmware, grouped into ten categories: feelings, catchphrases, people, work, programmer, daily life, surfing, fandom, shipping and initialisms. It works without a network and does not follow the day's trending list.

## Use

Startup opens the word list, never the hardware-test menu. The top bar shows "dictionary · position/total".

On a word card:

- UP and DOWN move through entries; a short OK also steps to the next entry.
- A long OK opens the initial page; from that page a long OK restores the full list.
- A long DOWN opens the category page; from that page a long OK restores the full list.
- A long UP jumps to the next initial in alphabetical order (wrapping after Z) and switches the filter to that initial's bucket.

Both pickers move the cursor with UP and DOWN and confirm with a short OK. Besides the large label, each picker shows one explanatory line and the first few entry names of that scope; the top bar shows the highlighted item and its count. The initial picker starts on the current entry's initial and the category picker on the current entry's category.

Each card shows the phrase (20 px), the reading and pinyin, the gloss and a category tag. The short gloss appears only when it adds information; when it repeats the phrase or the reading the card keeps the tag alone. A gloss that does not fit one line folds into two, preferring a break after a comma, enumeration comma or colon, keeping the lines balanced and never starting the second line with a full stop or comma.

The backlight dims after 20 idle seconds and the device deep-sleeps after 60; any button wakes it. The upper footer row carries the browse hint; the lower row rotates through the three long-press hints every 2.5 seconds.

## Content boundary

The entries are short explanations written for this application, not excerpts from the discontinued Xiaojicidian or any other dictionary. There is no submission flow and no live ranking; the edition keeps only phrases that are still common enough to browse with three buttons. A 2026 phrase is included only when several public round-ups list it, its meaning has generalised, and its current use is no longer tied to one person or one event (for example the 'raising lobsters' AI-agent fad, the resigned-opossum meme and the demand for evidence); one-week viral phrases and brand- or celebrity-bound phrases stay out.

## Implementation

- Entries and lookup live in `main/slang_core.c`: the table is grouped by category, each entry carries its category number, and the category names with their one-line hints sit in a table in the same file.
- Navigation lives in `main/slang_nav.c` and is pure logic: view, filter, cursor and the current match list are all there, and the UI only draws it. The initial jump and the pickers' confirm and clear paths are covered by host tests.
- Layout constants live in `main/slang_view.h` and the width and fold math in `main/slang_view.c`. Widths are not estimated: the font generator also emits `main/slang_font_metrics.h` with the real advance of every printable ASCII character and each punctuation mark the UI uses; the firmware looks the width up and the tests cross-check that table against the font files.
- On-screen text lives in `main/slang_ui_text.h` only; the font generator and the layout tests read it.
- The 16 px and 20 px fonts are generated by `tools/build_slang_font.py` from LXGW WenKai Regular v1.530 (OFL); the source font is not committed, a missing glyph fails the generator, and the packed bitmaps declare `stride = 1` (byte-aligned rows).

The on-device checklist is Chinese rendering, button feel, the long-press versus short-press distinction, and wake from deep sleep. On 2026-11-30 a trial build of the same v1.5 sources passed the checks for Chinese rendering, the three long presses, both pickers, dimming and wake from deep sleep.

## v1.5 layout and palette

The palette matches the family (EAR BUDDY, BREATHE, TUNER, IT Almanac): background #1B263B, card #24344D, edges #3A4C6E, secondary text #8D99AE; gold #FFD166 is this application's identity colour, used only in the top bar, the picker headline and the category tag. The v1.3 palette (background #102033, card #1A2E48, gold #F2C14E) was replaced in v1.5.

Layout (240x320, all checked by host tests):

- Top bar y=10: on the left "scope · position/total" in gold, on the right the battery level, right-aligned.
- Word card x=12 y=40 w=216 h=212 r=16: phrase at +16,+24 (20 px, at most 8 characters); reading line at +16,+60 (16 px: pinyin alone when the reading equals the phrase, the reading alone when the reading differs but the pinyin equals the phrase apart from letter case, otherwise "reading · pinyin"); gloss well at x=7 y=92 w=200 h=68 r=12, a darker inset with an edge, holding the 16 px gloss 184 px wide, vertically centred whether it takes one line or two; category tag row at y=176, the tag 24 px high with a rounded outline and gold text, the short gloss to its right in 16 px secondary text.
- Pickers: headline at y=52 (20 px gold), hint at y=96, sample entries at y=132, all centred.
- Footer rows at y=262 and y=292, 16 px secondary text.

Line boxes and ink: WenKai 16 px has a 20 px line box and baseline 5, 20 px has 25 and 6; CJK ink occupies rows 0..18 and 0..22 of the box, and adjacent text bands keep at least 4 px between their ink. Field caps are at most 8 characters for the phrase, 8 for the reading, 8 for the pinyin, 6 for the short gloss and 16 for the gloss, which must end with a full stop; `tests/test_slang_core.c` asserts them entry by entry, and `tests/test_slang_view.c` plus `tests/test_slang_layout.py` check every card and on-screen string against the real advance widths.
