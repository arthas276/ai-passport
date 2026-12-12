// tests/test_pw_view_layout.c - host test pinning the CARD screen geometry
// (pure macro assertions over main/pw_view.h; pw_view.h has no LVGL
// dependency, so this compiles like tests/test_pw_link.c). B12 moved the 8x10
// card grid right and tightened the cell pitch because the row numbers
// overlapped the cursor-row bar and the first column: the worst-case ink
// edges below come from the real lv_font_montserrat_14 metrics
// (managed_components/lvgl__lvgl/src/font/lv_font_montserrat_14.c):
//   - widest digit '4': advance 9.375 px -> half-width 4.7 px
//   - widest card-alphabet char 'W': advance 15.75 px, ink 16 px -> half 8.0 px
// Row-number labels center their text, so the advance-box center sits at
// ROWNUM_X + ROWNUM_W/2; cells center their char in CELL_W.
#include "pw_view.h"

#include <stdio.h>

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

/* Fixed point: every coordinate is scaled by 10 so the fractional ink
 * half-widths stay exact integers (4.7 px -> 47, 8.0 px -> 80). */
#define X10(v) ((v) * 10)
#define DIGIT_HALF_W_X10 47 /* widest digit '4': 9.375/2 px */
#define WIDE_HALF_W_X10 80  /* widest alphabet char 'W': 16/2 px */

static void test_rownum_clearance(void) {
    // Intent values pinned as equalities (N12): the numbers below are the
    // reviewed design, a silent change must fail here.
    expect(PW_VIEW_CARD_ROWNUM_X == 12, "row-number label starts at x=12");
    expect(PW_VIEW_GRID_X0 == 34, "grid starts at x=34");
    expect(PW_VIEW_CELL_W == 18, "cell width is 18 px");
    expect(PW_VIEW_CELL_PX == 19, "horizontal cell pitch is 19 px");
    // Row-number label box never reaches the grid left edge (N12)
    expect(PW_VIEW_CARD_ROWNUM_X + PW_VIEW_CARD_ROWNUM_W <= PW_VIEW_GRID_X0,
           "row-number label right edge stays left of the grid");
    // Row-number ink right edge (advance-box center + widest digit half)
    const int rownum_right_x10 =
        X10(PW_VIEW_CARD_ROWNUM_X) + X10(PW_VIEW_CARD_ROWNUM_W) / 2 +
        DIGIT_HALF_W_X10;
    // 1. must clear the cursor-row bar (starts at GRID_X0) by >= 4 px
    expect(rownum_right_x10 <= X10(PW_VIEW_GRID_X0 - 4),
           "row-number ink stays at least 4 px left of the cursor bar");
    // 2. first-column widest char ink left edge must clear the row number
    //    by >= 4 px
    const int first_col_left_x10 =
        X10(PW_VIEW_GRID_X0) + X10(PW_VIEW_CELL_W) / 2 - WIDE_HALF_W_X10;
    expect(first_col_left_x10 >= rownum_right_x10 + 40,
           "widest first-column char stays at least 4 px right of the "
           "row-number ink");
    // 4. the row-number label starts inside the panel (ink cannot reach x=12)
    expect(PW_VIEW_CARD_ROWNUM_X >= PW_VIEW_PANEL_X,
           "row-number label sits at or right of the panel left edge");
}

static void test_grid_fits_panel(void) {
    // Derived width stays pinned: 9 * 19 + 18 = 189, grid spans 34..223
    expect(PW_VIEW_GRID_W == 9 * PW_VIEW_CELL_PX + PW_VIEW_CELL_W,
           "GRID_W derives from CELL_PX and CELL_W");
    expect(PW_VIEW_GRID_W == 189, "grid width is 189 px");
    expect(PW_VIEW_GRID_X0 + PW_VIEW_GRID_W == 223,
           "grid spans 34..223");
    // Row 8 bottom edge stays inside the card panel (N12)
    expect(PW_VIEW_GRID_Y0 + 7 * PW_VIEW_CELL_PY + PW_VIEW_CELL_H <=
               PW_VIEW_CARD_PANEL_Y + PW_VIEW_CARD_PANEL_H,
           "row 8 bottom edge stays inside the card panel");
    // 3. grid right edge keeps >= 3 px inside the panel (panel 12..228,
    //    right margin 5 px)
    expect(PW_VIEW_GRID_X0 + PW_VIEW_GRID_W - 1 <=
               PW_VIEW_PANEL_X + PW_VIEW_PANEL_W - 1 - 3,
           "grid right edge keeps at least 3 px inside the panel");
}

static void test_cell_pitch(void) {
    // 5. a 1 px gutter between cells keeps the card grid readable
    expect(PW_VIEW_CELL_W <= PW_VIEW_CELL_PX - 1,
           "cell width leaves at least a 1 px gutter to the next cell");
    // Row pitch unchanged from v1.3: cells keep their 23 px height and the
    // 25 px row pitch (only the horizontal geometry moved).
    expect(PW_VIEW_CELL_H == 23 && PW_VIEW_CELL_PY == 25,
           "vertical cell metrics stay 23/25");
}

/* N13:加宽后的 HELP 面板(x=4、w=232)给 224 宽的说明行标签留出墨迹边距,
 * 且面板不得超出 240 px 屏幕。 */
static void test_help_panel(void) {
    expect(PW_VIEW_HELP_PANEL_W >= PW_VIEW_HELP_LABEL_W + 8,
           "HELP panel is at least 8 px wider than the help label");
    expect(PW_VIEW_HELP_PANEL_X >= 0 &&
               PW_VIEW_HELP_PANEL_X + PW_VIEW_HELP_PANEL_W <=
                   PW_VIEW_SCREEN_W,
           "HELP panel stays inside the screen");
}

int main(void) {
    test_rownum_clearance();
    test_grid_fits_panel();
    test_cell_pitch();
    test_help_panel();
    if (failures == 0) {
        printf("test_pw_view_layout: all pass\n");
        return 0;
    }
    printf("test_pw_view_layout: %d failure(s)\n", failures);
    return 1;
}
