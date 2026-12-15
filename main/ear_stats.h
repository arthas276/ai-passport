// ear_stats.h - STATS page text rows for EAR BUDDY. PURE C.
#pragma once
#include <stddef.h>
#include <stdint.h>

// One accuracy row for the STATS page: "<name> <pct>% <ok>/<tried>" with no
// spaces around "/", or "<name> --" when nothing was answered yet. The
// percentage rounds to nearest and never exceeds 100 (correct > tried is
// dirty data). snprintf return semantics; never overruns cap.
int ear_stats_acc_row(char *out, size_t cap, const char *name,
                      uint32_t tried, uint32_t correct);

// Streak shown in the quiz/review header. The XP milestones in ear_game.h
// (EAR_COMBO_BRONZE/GOLD) are separate; this is only the display threshold
// from the v2.0 header suffix.
#define EAR_STATS_COMBO_SHOW 3u
// Review misses print up to this count; above it the header shows "9999+"
// so the line cannot run off the panel.
#define EAR_STATS_MISS_CLAMP 9999u

// Solo quiz header: "Q <q>/<n> LV<lvl>", plus " x<combo>" when
// combo >= EAR_STATS_COMBO_SHOW. snprintf return semantics; never overruns
// cap.
int ear_stats_quiz_hdr(char *out, size_t cap, uint8_t q, uint8_t n,
                       uint8_t lvl, uint8_t combo);
// REVIEW header: "R <q>/<n> MISS <miss>", plus " x<combo>" when
// combo >= EAR_STATS_COMBO_SHOW. miss above EAR_STATS_MISS_CLAMP prints as
// "<EAR_STATS_MISS_CLAMP>+" so the line cannot run off the panel. snprintf
// return semantics; never overruns cap.
int ear_stats_review_hdr(char *out, size_t cap, uint8_t q, uint8_t n,
                         uint32_t miss, uint8_t combo);
