// ear_stats.c - STATS accuracy rows and quiz/review headers. PURE C.
#include "ear_stats.h"
#include <stdio.h>

int ear_stats_acc_row(char *out, size_t cap, const char *name,
                      uint32_t tried, uint32_t correct) {
    if (tried == 0) {
        return snprintf(out, cap, "%s --", name);
    }
    // Round to nearest (half up); 64-bit keeps correct * 100 from wrapping.
    uint64_t pct = ((uint64_t)correct * 100u + tried / 2u) / tried;
    if (pct > 100) pct = 100;   // dirty data never reads above 100%
    return snprintf(out, cap, "%s %u%% %lu/%lu", name, (unsigned)pct,
                    (unsigned long)correct, (unsigned long)tried);
}

int ear_stats_quiz_hdr(char *out, size_t cap, uint8_t q, uint8_t n,
                       uint8_t lvl, uint8_t combo) {
    if (combo >= EAR_STATS_COMBO_SHOW) {
        return snprintf(out, cap, "Q %u/%u LV%u x%u",
                        (unsigned)q, (unsigned)n, (unsigned)lvl,
                        (unsigned)combo);
    }
    return snprintf(out, cap, "Q %u/%u LV%u",
                    (unsigned)q, (unsigned)n, (unsigned)lvl);
}

int ear_stats_review_hdr(char *out, size_t cap, uint8_t q, uint8_t n,
                         uint32_t miss, uint8_t combo) {
    // "<clamp>" or "<clamp>+": clamping keeps the header inside the panel.
    char miss_txt[6];
    if (miss > EAR_STATS_MISS_CLAMP) {
        snprintf(miss_txt, sizeof(miss_txt), "%lu+",
                 (unsigned long)EAR_STATS_MISS_CLAMP);
    } else {
        snprintf(miss_txt, sizeof(miss_txt), "%lu", (unsigned long)miss);
    }
    if (combo >= EAR_STATS_COMBO_SHOW) {
        return snprintf(out, cap, "R %u/%u MISS %s x%u",
                        (unsigned)q, (unsigned)n, miss_txt, (unsigned)combo);
    }
    return snprintf(out, cap, "R %u/%u MISS %s",
                    (unsigned)q, (unsigned)n, miss_txt);
}
