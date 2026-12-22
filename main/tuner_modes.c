// tuner_modes.c - mode tables and small steppers. PURE C.
#include "tuner_modes.h"
#include "tuner_strings.h"

// String tunings, low to high in playing order; ukulele is reentrant
// (4th string G4 above C4). The low tunings (bass E1, 5-string B0, cello
// C2) rely on the v1.4 low-frequency detection path.
static const int16_t STRINGS[TUNER_MODE_COUNT][6] = {
    [TUNER_MODE_GUITAR]   = { 40, 45, 50, 55, 59, 64 },   // E2 A2 D3 G3 B3 E4
    [TUNER_MODE_UKULELE]  = { 69, 60, 64, 69, 0, 0 },    // G4 C4 E4 A4
    [TUNER_MODE_VIOLIN]   = { 55, 62, 69, 76, 0, 0 },    // G3 D4 A4 E5
    [TUNER_MODE_BASS]     = { 28, 33, 38, 43, 0, 0 },    // E1 A1 D2 G2
    [TUNER_MODE_BASS5]    = { 23, 28, 33, 38, 43, 0 },   // B0 E1 A1 D2 G2
    [TUNER_MODE_CELLO]    = { 36, 43, 50, 57, 0, 0 },    // C2 G2 D3 A3
    [TUNER_MODE_VIOLA]    = { 48, 55, 62, 69, 0, 0 },    // C3 G3 D4 A4
    [TUNER_MODE_BANJO]    = { 50, 55, 59, 62, 67, 0 },   // D3 G3 B3 D4 G4
};

static const char *MODE_NAMES[TUNER_MODE_COUNT] = {
    STR_MODE_CHROMATIC, STR_MODE_GUITAR, STR_MODE_UKULELE,
    STR_MODE_VIOLIN, STR_MODE_VOICE, STR_MODE_BASS,
    STR_MODE_BASS5, STR_MODE_CELLO, STR_MODE_VIOLA, STR_MODE_BANJO,
};

const char *tuner_mode_name(tuner_mode_t mode) {
    if (mode < 0 || mode >= TUNER_MODE_COUNT) return "?";
    return MODE_NAMES[mode];
}

int tuner_mode_string_count(tuner_mode_t mode) {
    switch (mode) {
    case TUNER_MODE_GUITAR: return 6;
    case TUNER_MODE_UKULELE: return 4;
    case TUNER_MODE_VIOLIN: return 4;
    case TUNER_MODE_BASS: return 4;
    case TUNER_MODE_BASS5: return 5;
    case TUNER_MODE_CELLO: return 4;
    case TUNER_MODE_VIOLA: return 4;
    case TUNER_MODE_BANJO: return 5;
    default: return 0;
    }
}

int16_t tuner_mode_string_midi(tuner_mode_t mode, int index) {
    int count = tuner_mode_string_count(mode);
    if (count == 0 || index < 0 || index >= count) return -1;
    return STRINGS[mode][index];
}

tuner_mode_t tuner_mode_next(tuner_mode_t mode) {
    return (tuner_mode_t)(((int)mode + 1) % TUNER_MODE_COUNT);
}

void tuner_strings_reset(tuner_strings_t *s) {
    s->index = 0;
    s->locked = false;
    s->done_mask = 0;
}

void tuner_strings_step(tuner_strings_t *s, tuner_mode_t mode, int delta) {
    int count = tuner_mode_string_count(mode);
    if (count == 0) return;
    s->index = ((s->index + delta) % count + count) % count;
    s->locked = false;
}

void tuner_strings_advance(tuner_strings_t *s, tuner_mode_t mode) {
    int count = tuner_mode_string_count(mode);
    if (count == 0) return;
    s->done_mask |= (uint8_t)(1u << s->index);
    s->index = (s->index + 1) % count;
    s->locked = false;
}

bool tuner_strings_all_done(const tuner_strings_t *s, tuner_mode_t mode) {
    int count = tuner_mode_string_count(mode);
    if (count == 0) return false;
    return s->done_mask == (uint8_t)((1u << count) - 1u);
}

int16_t tuner_transpose_midi(int16_t midi, int semis) {
    if (midi < 0) return -1;
    int16_t m = (int16_t)(midi + semis);
    if (m < 21) m = 21;
    if (m > 108) m = 108;
    return m;
}

void tuner_range_reset(tuner_range_t *r) {
    r->lowest = -1;
    r->highest = -1;
}

void tuner_range_update(tuner_range_t *r, int16_t midi) {
    if (midi < 0) return;
    if (r->lowest < 0 || midi < r->lowest) r->lowest = midi;
    if (r->highest < 0 || midi > r->highest) r->highest = midi;
}
