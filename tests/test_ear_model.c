// Host test for the quiz model: question validity, grading, level adjust.
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ear_game.h"
#include "ear_seq.h"

int main(void)
{
    srand(1);   // deterministic run

    ear_session_t s;
    ear_model_session_init(&s, EAR_MODE_INTERVAL, 1);
    assert(s.index == 0 && s.score == 0 && s.combo == 0 && s.best_combo == 0);

    // 200 generated questions must be internally consistent.
    ear_question_t q;
    uint8_t prev = 0xFF;
    for (int i = 0; i < 200; i++) {
        ear_model_next_question(&s, &q);
        assert(q.root >= 60 && q.root <= 69);
        uint8_t n = EAR_LEVEL_OPT_COUNT[s.mode][s.level - 1];
        int answer_in_options = 0;
        for (uint8_t k = 0; k < n; k++) {
            assert(q.options[k] < EAR_KIND_COUNT);
            for (uint8_t j = 0; j < k; j++) {
                assert(q.options[j] != q.options[k]);   // no dup options
            }
            if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
        }
        assert(answer_in_options);
        assert((uint8_t)q.answer != prev);              // no adjacent repeat
        prev = (uint8_t)q.answer;

        if ((i + 1) % 100 == 0) s.level = 2;   // exercise L2 tables too
    }

    // v1.9: every level of both quiz modes must produce valid questions
    // (options unique and in range, answer present, no adjacent repeat),
    // and inversions only appear for CHORD L5.
    for (int mode = 0; mode <= 1; mode++) {
        for (int lvl = 1; lvl <= (int)EAR_QUIZ_LEVEL_MAX; lvl++) {
            ear_model_session_init(&s, (ear_mode_t)mode, (uint8_t)lvl);
            uint8_t prev = 0xFF;
            bool inv_seen = false;
            for (int i = 0; i < 200; i++) {
                ear_model_next_question(&s, &q);
                uint8_t n = EAR_LEVEL_OPT_COUNT[s.mode][s.level - 1];
                assert(n >= 2 && n <= EAR_OPTS_MAX);
                int answer_in_options = 0;
                for (uint8_t k = 0; k < n; k++) {
                    assert(q.options[k] < EAR_KIND_COUNT);
                    for (uint8_t j = 0; j < k; j++) {
                        assert(q.options[j] != q.options[k]);
                    }
                    if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
                }
                assert(answer_in_options);
                assert((uint8_t)q.answer != prev);
                prev = (uint8_t)q.answer;
                if (s.mode == EAR_MODE_CHORD && s.level == EAR_QUIZ_LEVEL_MAX) {
                    assert(q.inv < EAR_KINDS[q.answer].len);
                    if (q.inv != 0) inv_seen = true;
                } else {
                    assert(q.inv == 0);
                }
                if (s.mode == EAR_MODE_CHORD) assert(q.dir == EAR_DIR_UP);
            }
            // L5 chord draws must exercise at least one inverted voicing.
            if (s.mode == EAR_MODE_CHORD) {
                assert(s.level < EAR_QUIZ_LEVEL_MAX || inv_seen);
            }
        }
    }

    // Direction gating (PRD 3.1, v1.6): L1 UP only, L2 adds DOWN, L3 adds
    // HARM; L4/L5 (v1.9) keep the full span. Every allowed direction occurs
    // across 300 draws (fixed seed).
    for (int lvl = 1; lvl <= (int)EAR_QUIZ_LEVEL_MAX; lvl++) {
        ear_model_session_init(&s, EAR_MODE_INTERVAL, (uint8_t)lvl);
        bool seen[EAR_DIR_COUNT] = { false };
        for (int i = 0; i < 300; i++) {
            ear_model_next_question(&s, &q);
            assert(q.dir < EAR_DIR_COUNT);
            if (lvl == 1) assert(q.dir == EAR_DIR_UP);
            if (lvl == 2) assert(q.dir == EAR_DIR_UP || q.dir == EAR_DIR_DOWN);
            seen[q.dir] = true;
        }
        assert(seen[EAR_DIR_UP]);
        if (lvl >= 2) assert(seen[EAR_DIR_DOWN]);
        if (lvl >= 3) assert(seen[EAR_DIR_HARM]);
    }
    // Chord questions ignore direction (always UP).
    ear_model_session_init(&s, EAR_MODE_CHORD, 3);
    for (int i = 0; i < 50; i++) {
        ear_model_next_question(&s, &q);
        assert(q.dir == EAR_DIR_UP);
    }

    // Weakness weighting (v1.8): NULL reset keeps drawing valid questions;
    // a heavily-missed kind is drawn far more often than the rest.
    ear_model_set_miss(NULL);
    ear_model_session_init(&s, EAR_MODE_INTERVAL, 2);
    for (int i = 0; i < 100; i++) {
        ear_model_next_question(&s, &q);
        assert((uint8_t)q.answer < EAR_KIND_COUNT);
    }
    uint32_t miss[EAR_KIND_COUNT] = { 0 };
    miss[EAR_KIND_MIN3] = 100;   // capped at +15 but still dominant
    miss[EAR_KIND_P4] = 2;
    ear_model_set_miss(miss);
    ear_model_session_init(&s, EAR_MODE_INTERVAL, 2);
    int n_min3 = 0, n_others = 0;
    for (int i = 0; i < 1000; i++) {
        ear_model_next_question(&s, &q);
        if ((uint8_t)q.answer == EAR_KIND_MIN3) n_min3++; else n_others++;
    }
    // weights: min3 = 16, P4 = 3, others = 1 (4 options at L2). The
    // anti-repeat rule caps min3 at ~every other question, so a decisive
    // rise over the uniform 25% (without hitting pure alternation) passes.
    assert(n_min3 > 350 && n_min3 < 560);
    assert(n_others > 400);
    ear_model_set_miss(NULL);

        // Grading: correct choice advances score/combo; wrong resets combo only.
    ear_model_session_init(&s, EAR_MODE_CHORD, 2);
    ear_model_next_question(&s, &q);
    int ans_idx = -1;
    for (uint8_t k = 0; k < EAR_LEVEL_OPT_COUNT[EAR_MODE_CHORD][1]; k++) {
        if (q.options[k] == (uint8_t)q.answer) ans_idx = k;
    }
    assert(ans_idx >= 0);
    assert(ear_model_grade(&s, &q, (uint8_t)ans_idx));
    assert(s.score == 1 && s.combo == 1 && s.best_combo == 1);
    assert(!ear_model_grade(&s, &q, (uint8_t)(ans_idx ^ 1)));
    assert(s.combo == 0 && s.score == 1);

    // Level adjust boundaries (PRD 3.1). Quiz modes cap at 5, pitch-flow
    // modes at 3 (v1.9 signature takes the ceiling explicitly).
    bool ch = false;
    assert(auto_level_adjust(1, 8, EAR_LEVEL_MAX, &ch) == 2 && ch);
    assert(auto_level_adjust(3, 10, EAR_LEVEL_MAX, &ch) == 3 && !ch);
    assert(auto_level_adjust(2, 4, EAR_LEVEL_MAX, &ch) == 1 && ch);
    assert(auto_level_adjust(1, 4, EAR_LEVEL_MAX, &ch) == 1 && !ch);
    assert(auto_level_adjust(2, 6, EAR_LEVEL_MAX, &ch) == 2 && !ch);
    assert(auto_level_adjust(3, 4, EAR_LEVEL_MAX, &ch) == 2 && ch);
    assert(auto_level_adjust(4, 9, EAR_QUIZ_LEVEL_MAX, &ch) == 5 && ch);
    assert(auto_level_adjust(5, 10, EAR_QUIZ_LEVEL_MAX, &ch) == 5 && !ch);
    assert(auto_level_adjust(5, 3, EAR_QUIZ_LEVEL_MAX, &ch) == 4 && ch);

    // v1.9 kind table: wider intervals carry the right semitone spans and
    // the minor seventh chord carries the right offsets; new labels are
    // distinct from every label offered in the same level option list.
    assert(EAR_KINDS[EAR_KIND_MIN6].semis == 8);
    assert(EAR_KINDS[EAR_KIND_MAJ6].semis == 9);
    assert(EAR_KINDS[EAR_KIND_MIN7I].semis == 10);
    assert(EAR_KINDS[EAR_KIND_MAJ7I].semis == 11);
    assert(EAR_KINDS[EAR_KIND_OCT].semis == 12);
    assert(EAR_KINDS[EAR_KIND_MIN7C].len == 4);
    assert(EAR_KINDS[EAR_KIND_MIN7C].chord[1] == 3 &&
           EAR_KINDS[EAR_KIND_MIN7C].chord[2] == 7 &&
           EAR_KINDS[EAR_KIND_MIN7C].chord[3] == 10);

    // Perfect session bonus flag.
    ear_model_session_init(&s, EAR_MODE_INTERVAL, 1);
    s.score = EAR_QUESTIONS_PER_SESSION;
    assert(ear_model_perfect(&s));
    s.score = 9;
    assert(!ear_model_perfect(&s));

    // ---- REVIEW mode (v2.0) ----
    memset(miss, 0, sizeof(miss));
    uint8_t pool[EAR_KIND_COUNT];
    assert(ear_model_review_pool(miss, pool) == 0);          // empty book
    assert(ear_model_review_total(miss) == 0);
    miss[EAR_KIND_MIN3] = 2;
    miss[EAR_KIND_MAJ] = 1;
    uint8_t pn = ear_model_review_pool(miss, pool);
    assert(pn == 2 && pool[0] == EAR_KIND_MIN3 && pool[1] == EAR_KIND_MAJ);
    assert(ear_model_review_total(miss) == 3);

    // 300 review questions: answer always in the pool, options are 4,
    // unique, all same category as the answer, answer present, no adjacent
    // repeat while the pool allows it (pool has 2 kinds here).
    uint8_t rprev = 0xFF;
    for (int i = 0; i < 300; i++) {
        ear_model_review_question(miss, pool, pn, rprev, &q);
        int in_pool = 0;
        for (uint8_t k = 0; k < pn; k++) if (pool[k] == (uint8_t)q.answer) in_pool = 1;
        assert(in_pool);
        int answer_in_options = 0;
        bool chord_q = (EAR_KINDS[q.answer].semis == 0xFF);
        for (uint8_t k = 0; k < 4; k++) {
            assert(q.options[k] < EAR_KIND_COUNT);
            assert((EAR_KINDS[q.options[k]].semis == 0xFF) == chord_q);
            for (uint8_t j = 0; j < k; j++)
                assert(q.options[j] != q.options[k]);
            if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
        }
        assert(answer_in_options);
        if (pn > 1) assert((uint8_t)q.answer != rprev);
        rprev = (uint8_t)q.answer;
    }

    // Graduate: correct answer decrements, floors at 0.
    assert(ear_model_review_graduate(miss, EAR_KIND_MIN3) == 1);
    assert(ear_model_review_graduate(miss, EAR_KIND_MIN3) == 0);
    assert(ear_model_review_graduate(miss, EAR_KIND_MIN3) == 0);
    assert(ear_model_review_total(miss) == 1);

    // ---- v2.2 listen modes (SCALE / CADENCE) ----
    // Index foundations: new kinds append after the frozen 0..17 set and the
    // mode values stay fixed (persisted data keys off both).
    assert(EAR_MODE_SCALE == 3 && EAR_MODE_CADENCE == 4);
    assert(EAR_KIND_SCL_MAJ == 18 && EAR_KIND_SCL_MIN == 19 &&
           EAR_KIND_SCL_HARM == 20 && EAR_KIND_SCL_PMAJ == 21 &&
           EAR_KIND_SCL_PMIN == 22 && EAR_KIND_SCL_BLUES == 23);
    assert(EAR_KIND_CAD_AUTH == 24 && EAR_KIND_CAD_PLAG == 25 &&
           EAR_KIND_CAD_HALF == 26 && EAR_KIND_CAD_DECEP == 27);
    assert(EAR_KIND_COUNT == 28);

    // Kinds 0..17 live in the NVS miss blob: every field must stay
    // byte-identical to the pre-v2.2 table (written out in full here).
    static const ear_kind_info_t FROZEN[18] = {
        {"m2", 1, 0, {0}},  {"M2", 2, 0, {0}},
        {"m3", 3, 0, {0}},  {"M3", 4, 0, {0}},
        {"P4", 5, 0, {0}},  {"P5", 7, 0, {0}},
        {"dim", 0xFF, 3, {0, 3, 6, 0}},   {"min", 0xFF, 3, {0, 3, 7, 0}},
        {"maj", 0xFF, 3, {0, 4, 7, 0}},   {"aug", 0xFF, 3, {0, 4, 8, 0}},
        {"M7", 0xFF, 4, {0, 4, 7, 11}},   {"7", 0xFF, 4, {0, 4, 7, 10}},
        {"m6", 8, 0, {0}},   {"M6", 9, 0, {0}},
        {"m7", 10, 0, {0}},  {"M7i", 11, 0, {0}},
        {"P8", 12, 0, {0}},
        {"m7c", 0xFF, 4, {0, 3, 7, 10}},
    };
    for (int k = 0; k < 18; k++) {
        assert(strcmp(EAR_KINDS[k].label, FROZEN[k].label) == 0);
        assert(EAR_KINDS[k].semis == FROZEN[k].semis);
        assert(EAR_KINDS[k].len == FROZEN[k].len);
        assert(memcmp(EAR_KINDS[k].chord, FROZEN[k].chord,
                      sizeof(FROZEN[k].chord)) == 0);
    }

    // New kinds: labels as designed (pixel width is pinned by
    // tests/test_ear_labels.py), no pitch payload - ear_seq.c owns the plan.
    static const char *NEW_LABELS[10] = {
        "MAJOR", "MINOR", "HARM", "P.MAJ", "P.MIN", "BLUES",
        "V-I", "IV-I", "IV-V", "V-vi",
    };
    for (int k = 18; k < 28; k++) {
        assert(strcmp(EAR_KINDS[k].label, NEW_LABELS[k - 18]) == 0);
        assert(EAR_KINDS[k].semis == 0xFF && EAR_KINDS[k].len == 0);
        assert(EAR_KINDS[k].chord[0] == 0 && EAR_KINDS[k].chord[1] == 0 &&
               EAR_KINDS[k].chord[2] == 0 && EAR_KINDS[k].chord[3] == 0);
    }

    // Level option tables per the v2.2 grid; rows 4/5 stay unused.
    static const uint8_t OPT_COUNT[2][EAR_QUIZ_LEVEL_MAX] = {
        {2, 4, 6, 0, 0},   // SCALE
        {2, 4, 4, 0, 0},   // CADENCE
    };
    for (int m = 0; m < 2; m++) {
        ear_mode_t mode = (m == 0) ? EAR_MODE_SCALE : EAR_MODE_CADENCE;
        for (int lvl = 1; lvl <= (int)EAR_QUIZ_LEVEL_MAX; lvl++) {
            assert(EAR_LEVEL_OPT_COUNT[mode][lvl - 1] == OPT_COUNT[m][lvl - 1]);
        }
    }

    // Every level of both modes produces valid questions: options are a
    // permutation of the level table row, the answer is among them, the
    // answer category matches the mode, adjacent answers never repeat
    // unless the level offers only 2 options (the anti-repeat draw can then
    // legitimately fail), directions follow the v2.2 rules and inversions
    // never appear.
    for (int m = 0; m < 2; m++) {
        ear_mode_t mode = (m == 0) ? EAR_MODE_SCALE : EAR_MODE_CADENCE;
        for (int lvl = 1; lvl <= (int)EAR_LISTEN_LEVEL_MAX; lvl++) {
            ear_model_session_init(&s, mode, (uint8_t)lvl);
            uint8_t lprev = 0xFF;
            bool down_seen = false;
            for (int i = 0; i < 300; i++) {
                ear_model_next_question(&s, &q);
                uint8_t n = EAR_LEVEL_OPT_COUNT[mode][s.level - 1];
                assert(q.root >= 60 && q.root <= 69);
                assert(q.inv == 0);
                const uint8_t *row = EAR_LEVELS[mode][s.level - 1];
                int answer_in_options = 0;
                for (uint8_t k = 0; k < n; k++) {
                    int in_row = 0;
                    for (uint8_t j = 0; j < n; j++) {
                        if (row[j] == q.options[k]) in_row = 1;
                    }
                    assert(in_row);
                    for (uint8_t j = 0; j < k; j++) {
                        assert(q.options[j] != q.options[k]);
                    }
                    if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
                }
                assert(answer_in_options);
                if (mode == EAR_MODE_SCALE) {
                    assert(ear_kind_cat(q.answer) == EAR_CAT_SCALE);
                } else {
                    assert(ear_kind_cat(q.answer) == EAR_CAT_CADENCE);
                }
                if (n > 2) assert((uint8_t)q.answer != lprev);
                lprev = (uint8_t)q.answer;
                if (mode == EAR_MODE_CADENCE) {
                    assert(q.dir == EAR_DIR_UP);
                } else if (lvl == 1) {
                    assert(q.dir == EAR_DIR_UP);
                } else {
                    assert(q.dir == EAR_DIR_UP || q.dir == EAR_DIR_DOWN);
                    if (q.dir == EAR_DIR_DOWN) down_seen = true;
                }
            }
            // L2+ scale runs must actually mix both directions (fixed seed).
            if (mode == EAR_MODE_SCALE && lvl >= 2) assert(down_seen);
        }
    }

    // Defensive level clamping (v2.2 review): session_init clamps the level
    // into the mode's own range, so out-of-range inputs (0, the quiz-level
    // values 4/5, 255) still produce legal questions with the clamped row's
    // option count and the answer among the options.
    {
        static const uint8_t bad_levels[4] = { 0, 4, 5, 255 };
        static const uint8_t want_n[2][4] = {
            { 2, 6, 6, 6 },   // SCALE clamps to 1 / 3 / 3 / 3
            { 2, 4, 4, 4 },   // CADENCE clamps to 1 / 3 / 3 / 3
        };
        for (int m = 0; m < 2; m++) {
            ear_mode_t mode = (m == 0) ? EAR_MODE_SCALE : EAR_MODE_CADENCE;
            for (int i = 0; i < 4; i++) {
                ear_model_session_init(&s, mode, bad_levels[i]);
                assert(s.level == 1 || s.level == EAR_LISTEN_LEVEL_MAX);
                assert(EAR_LEVEL_OPT_COUNT[mode][s.level - 1] == want_n[m][i]);
                ear_model_next_question(&s, &q);
                uint8_t n = EAR_LEVEL_OPT_COUNT[mode][s.level - 1];
                assert(n == want_n[m][i]);
                int answer_in_options = 0;
                for (uint8_t k = 0; k < n; k++) {
                    assert(q.options[k] < EAR_KIND_COUNT);
                    for (uint8_t j = 0; j < k; j++)
                        assert(q.options[j] != q.options[k]);
                    if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
                }
                assert(answer_in_options);
            }
        }
    }

    // The n == 0 fallback inside next_question (v2.2 review): a hand-built
    // session that bypasses session_init and points at a zeroed row must
    // fall back to the mode's first row instead of dividing by zero.
    {
        ear_session_t raw;
        memset(&raw, 0, sizeof(raw));
        raw.mode = EAR_MODE_SCALE;
        raw.level = 4;
        raw.prev_kind = 0xFFu;
        ear_model_next_question(&raw, &q);
        assert(raw.level == EAR_LEVEL_MIN);
        assert(EAR_LEVEL_OPT_COUNT[EAR_MODE_SCALE][0] == 2);
        int answer_in_options = 0;
        for (uint8_t k = 0; k < 2; k++) {
            if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
        }
        assert(answer_in_options);
    }

    // Golden pin on the review distractor pools (v2.2 review finding):
    // design 2.3 keeps the interval/chord confusion-pool ORDER fixed. With
    // a single-kind pool the answer is forced, so the three distractors
    // must be exactly the first three pool entries after the answer -
    // written out as sorted sets below. Reversing REVIEW_POOL_INTERVAL or
    // REVIEW_POOL_CHORD pulls kinds from the pool tail instead and must
    // fail here. (Sorted-set compare, seeded run: stable across libcs.)
    srand(7);
    {
        static const uint8_t WANT_INT[4] = {   // MIN3 + pool head MIN2/MAJ2/MAJ3
            EAR_KIND_MIN2, EAR_KIND_MAJ2, EAR_KIND_MIN3, EAR_KIND_MAJ3,
        };
        static const uint8_t WANT_CHD[4] = {   // MAJ + pool head DIM/MIN/AUG
            EAR_KIND_DIM, EAR_KIND_MIN, EAR_KIND_MAJ, EAR_KIND_AUG,
        };
        const ear_kind_t answer[2] = { EAR_KIND_MIN3, EAR_KIND_MAJ };
        const uint8_t *want[2] = { WANT_INT, WANT_CHD };
        uint32_t miss0[EAR_KIND_COUNT] = { 0 };
        uint8_t one[1];
        for (int c = 0; c < 2; c++) {
            one[0] = (uint8_t)answer[c];
            ear_model_review_question(miss0, one, 1, 0xFF, &q);
            uint8_t got[4];
            memcpy(got, q.options, sizeof(got));
            for (uint8_t a = 0; a < 3; a++) {          // selection sort
                for (uint8_t b = (uint8_t)(a + 1); b < 4; b++) {
                    if (got[b] < got[a]) {
                        uint8_t tmp = got[a]; got[a] = got[b]; got[b] = tmp;
                    }
                }
            }
            assert(memcmp(got, want[c], 4) == 0);
            assert((uint8_t)q.answer == (uint8_t)answer[c]);
        }
    }

    // Review questions for the new categories: miss-weighted answer from the
    // pool, 4 unique options all inside the answer's category pool, scales
    // run up or down, cadences are direction-less.
    memset(miss, 0, sizeof(miss));
    miss[EAR_KIND_SCL_MAJ] = 3;
    miss[EAR_KIND_SCL_BLUES] = 1;
    miss[EAR_KIND_CAD_AUTH] = 2;
    miss[EAR_KIND_CAD_HALF] = 1;
    pn = ear_model_review_pool(miss, pool);
    assert(pn == 4);
    static const uint8_t SCALE_SET[6] = {
        EAR_KIND_SCL_MAJ, EAR_KIND_SCL_MIN, EAR_KIND_SCL_HARM,
        EAR_KIND_SCL_PMAJ, EAR_KIND_SCL_PMIN, EAR_KIND_SCL_BLUES,
    };
    static const uint8_t CAD_SET[4] = {
        EAR_KIND_CAD_AUTH, EAR_KIND_CAD_PLAG, EAR_KIND_CAD_HALF,
        EAR_KIND_CAD_DECEP,
    };
    rprev = 0xFF;
    bool rev_down = false;
    for (int i = 0; i < 400; i++) {
        ear_model_review_question(miss, pool, pn, rprev, &q);
        int in_pool = 0;
        for (uint8_t k = 0; k < pn; k++) {
            if (pool[k] == (uint8_t)q.answer) in_pool = 1;
        }
        assert(in_pool);
        ear_kind_cat_t cat = ear_kind_cat(q.answer);
        assert(cat == EAR_CAT_SCALE || cat == EAR_CAT_CADENCE);
        const uint8_t *set = (cat == EAR_CAT_SCALE) ? SCALE_SET : CAD_SET;
        uint8_t set_n = (cat == EAR_CAT_SCALE) ? 6 : 4;
        int answer_in_options = 0;
        for (uint8_t k = 0; k < 4; k++) {
            int in_set = 0;
            for (uint8_t j = 0; j < set_n; j++) {
                if (set[j] == q.options[k]) in_set = 1;
            }
            assert(in_set);
            for (uint8_t j = 0; j < k; j++) {
                assert(q.options[j] != q.options[k]);
            }
            if (q.options[k] == (uint8_t)q.answer) answer_in_options = 1;
        }
        assert(answer_in_options);
        if (pn > 1) assert((uint8_t)q.answer != rprev);
        rprev = (uint8_t)q.answer;
        if (cat == EAR_CAT_SCALE) {
            assert(q.dir == EAR_DIR_UP || q.dir == EAR_DIR_DOWN);
            if (q.dir == EAR_DIR_DOWN) rev_down = true;
        } else {
            assert(q.dir == EAR_DIR_UP);
        }
    }
    assert(rev_down);   // random run directions occur (fixed seed)
    memset(miss, 0, sizeof(miss));

    // Every chord kind must fit the synth voice array (ear_audio.c
    // play_together starts one voice per chord tone). A 4-tone chord against
    // EAR_TONE_MAX_VOICES == 3 wrote past the array and crashed the audio
    // task on the first seventh-chord question (device, 2026-12-15).
    assert(EAR_TONE_MAX_VOICES >= 4);
    for (int k = 0; k < EAR_KIND_COUNT; k++) {
        const ear_kind_info_t *info = &EAR_KINDS[k];
        if (info->len == 0) continue;             // interval or sequence kind
        assert(info->semis == 0xFF);              // a chord: offsets, not a span
        assert(info->len <= EAR_TONE_MAX_VOICES);
        assert(info->len <= (int)(sizeof(info->chord) / sizeof(info->chord[0])));
        for (int t = 0; t < info->len; t++) {
            assert(info->chord[t] <= 24);         // stays inside two octaves
        }
    }
    int four_tone = 0, three_tone = 0;
    for (int k = 0; k < EAR_KIND_COUNT; k++) {
        if (EAR_KINDS[k].len == 4) four_tone++;
        if (EAR_KINDS[k].len == 3) three_tone++;
    }
    assert(three_tone == 4 && four_tone == 3);    // dim/min/maj/aug, M7/7/m7c

    printf("model: grading + level adjust + L4/L5 + review + chord voices ok\n");
    return 0;
}
