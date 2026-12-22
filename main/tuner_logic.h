// tuner_logic.h - per-frame tuning decision state machine for TUNER. PURE C.
// Extracted verbatim from tuner_ui.c's tuner_ui_handle_audio (v1.3) so the
// judgement logic is host-testable: the UI now calls tuner_logic_frame()
// once per audio event and only draws the fields of tuner_logic_out_t.
// Freeze (pause) stays a UI decision - the module never acts on the flag,
// tuner_logic_t.frozen is storage only. No IDF/LVGL/FreeRTOS includes.
#pragma once
#include "tuner.h"
#include "tuner_modes.h"

// One audio event, taken straight from tuner_event_t (hz/conf). The module
// derives midi and cents itself with tuner_note_cents().
typedef struct { float hz; float conf; } tuner_logic_in_t;

typedef enum {
    TUNL_NONE = 0,   // no status text
    TUNL_LOW,        // below the target
    TUNL_HIGH,       // above the target
    TUNL_INTUNE,     // locked in tune this moment
    TUNL_ALLDONE,    // every string of the mode is done
} tuner_logic_state_t;

// Persistent judgement state, owned by the UI layer. Mode change calls
// tuner_logic_reset(); leaving the picker/settings screen calls
// tuner_logic_break(); manual string stepping calls tuner_logic_step_string().
// The owner MUST call tuner_logic_reset() before first use: a zero-initialised
// struct starts with lock_armed == false, so its first lock would not chime
// (the v1.3 static initialiser had lock_armed = true; only reset sets it now).
typedef struct {
    bool frozen;
    uint8_t lock_cnt;
    bool lock_armed;
    float cents_ema;
    bool ema_valid;
    tuner_strings_t strings;
    tuner_range_t range;
} tuner_logic_t;

// What the UI renders for this frame.
typedef struct {
    bool voiced;                 // a usable pitch this frame
    int16_t note;                // sounding MIDI to show (-1 = "--")
    float hz;                    // readout frequency
    float cents;                 // deviation against the reference
    tuner_logic_state_t state;
    float marker_cents;          // needle position after the EMA
    bool chime;                  // fire the lock chime in this frame
    bool strings_changed;        // dots / aux line need a refresh
    float conf;                  // echoed from the input for stage 2 (unused here)
} tuner_logic_out_t;

void tuner_logic_reset(tuner_logic_t *st);                         // mode change
void tuner_logic_break(tuner_logic_t *st);     // back from picker/settings
void tuner_logic_step_string(tuner_logic_t *st, tuner_mode_t mode, int delta);
void tuner_logic_frame(tuner_logic_t *st, tuner_mode_t mode,
                       const tuner_logic_in_t *in, tuner_logic_out_t *out);
