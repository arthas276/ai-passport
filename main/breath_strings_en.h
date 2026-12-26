// Hand-maintained English UI strings for the BREATH_LANG=en build only.
// The wording follows v1.3 where possible; deliberate departures are the
// phase words IN/HOLD/OUT, ALL DONE, CYC, RUNS, NOTHING YET, and the
// HOLD-based hints. The macro set must stay identical to the
// generated main/breath_strings.h (43 STR_* defines, same order); the
// generated file remains the Chinese source of truth. Line widths are
// checked by tests/test_breath_en_layout.py against frozen Montserrat
// advance tables. Keep this file pure ASCII.
#pragma once

#define STR_MODE_FLOW "FLOW"
#define STR_MODE_CALM "CALM"
#define STR_MODE_SIGH "SIGH"
#define STR_MODE_BOX "BOX"
#define STR_MODE_SLEEP "SLEEP"
#define STR_MODE_WAKE "WAKE"
#define STR_MODE_YOURS "YOURS"
#define STR_SETUP "SETUP"
#define STR_SET_DUR "DURATION"
#define STR_SET_GLOW "GLOW"
#define STR_SET_VOL "VOLUME"
#define STR_SET_STATS "STATS"
#define STR_DUR_FREE "FREE"
#define STR_GLOW_BRIGHT "BRIGHT"
#define STR_GLOW_NIGHT "NIGHT"
#define STR_GLOW_DARK "DARK"
#define STR_EDIT_IN "IN"
#define STR_EDIT_HOLD "HOLD"
#define STR_EDIT_OUT "OUT"
#define STR_EDIT_HOLD2 "HOLD2"
#define STR_UNIT_SEC "s"
#define STR_PHASE_READY "GET READY"
#define STR_PHASE_TOPUP "TOP UP"
#define STR_SESSION_END "HOLD OK: END"
#define STR_SESSION_CYC "CYC"
#define STR_SUM_TITLE "ALL DONE"
#define STR_SUM_CYC_UNIT "CYCLES"
#define STR_SUM_PACE "PACE"
#define STR_SUM_TOTAL "TOTAL"
#define STR_SUM_SESSIONS "TOTAL"
#define STR_SUM_MILESTONE "MILESTONE"
#define STR_UNIT_MIN "MIN"
#define STR_UNIT_TIMES "RUNS"
#define STR_UNIT_PER_MIN "/ MIN"
#define STR_HINT_SET "OK: SET   HOLD OK: BACK"
#define STR_HINT_EDIT "UP/DOWN: SEC  OK: NEXT"
#define STR_HINT_SAVE "OK: SAVE  HOLD OK: BACK"
#define STR_HINT_VOL "UP/DOWN: SET   OK: BACK"
#define STR_HINT_OKHOME "OK: HOME"
#define STR_HINT_BACK "OK: BACK"
#define STR_STATS_LAST "LAST"
#define STR_STATS_EMPTY "NOTHING YET"
#define STR_STATS_TOTAL "TOTAL"
