// breath_text.h - compile-time UI language and font aliases for BREATHE.
//
// BREATH_LANG_EN (set by main/CMakeLists.txt from the BREATH_LANG
// environment variable) selects the English default build; without it the
// Chinese default build keeps using the generated breath_strings.h and the
// WenKai 20 px subset, so its preprocessed UI code is unchanged.
//
// BREATHE_TEXT_FONT is the primary text font (titles, row names, phase
// words): WenKai 20 px subset in the Chinese build, Montserrat 20 in the
// English one. BREATHE_VALUE_FONT is the secondary/value font (sub-lines,
// numeric values, hint pill labels): WenKai 20 in Chinese, Montserrat 14
// in English. The WenKai subset carries all digits plus '%', ',', '.',
// '/' and 23 uppercase letters (A-I, K-P, R-Y, missing J/Q/Z); it has no
// lowercase letters and none of '- : +', so the en build cannot reuse it.
#pragma once
#include "lvgl.h"
#if defined(BREATH_LANG_EN) && BREATH_LANG_EN
#include "breath_strings_en.h"
#define BREATHE_TEXT_FONT   (&lv_font_montserrat_20)
#define BREATHE_VALUE_FONT  (&lv_font_montserrat_14)
#define BREATHE_SUM_SEP     " - "
#else
#include "breath_strings.h"
LV_FONT_DECLARE(breath_font_20);
#define BREATHE_TEXT_FONT   (&breath_font_20)
#define BREATHE_VALUE_FONT  (&breath_font_20)
#define BREATHE_SUM_SEP     " · "
#endif
