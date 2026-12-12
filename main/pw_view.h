// main/pw_view.h - single source of truth for the password card's look: the
// family night-blue palette (same six values as the OTP token v1.7 design,
// otp-fix/main/otp_view.h) plus the card-panel layout metrics for the
// 240x320 portrait screen. pwcard_app.c only references the macros below;
// no color literals live in the app anymore.
//
// Layout grammar: every screen paints PW_VIEW_C_BG, a pw_font_22 title at
// the top, the content on a CARD-colored rounded panel (radius 16, no
// border, no shadow; every panel is x=12, w=216 except the HELP panel,
// which is x=4, w=232 - same width as the footer bar), and a DIM footer
// hint at the bottom.
#pragma once

/* ---- 家族夜航蓝 ---- */
#define PW_VIEW_C_BG     0x1B263Bu /* 屏幕背景 */
#define PW_VIEW_C_CARD   0x24344Du /* 卡片面板、toast 底块 */
#define PW_VIEW_C_TRACK  0x3A4C6Eu /* 选中行底、游标行条、倒计时条轨道、轮框线 */
#define PW_VIEW_C_INK    0xEDEFF3u /* 主文字、标题、单元格、当前值 */
#define PW_VIEW_C_DIM    0x8D99AEu /* 次要文字、底栏提示、未选中项 */
#define PW_VIEW_C_ACCENT 0xFFD166u /* 强调：步骤徽标、当前结果、倒计时条填充 */
#define PW_VIEW_C_ALERT  0xEE6C4Du /* 告警：存储不可用正文、显示最后 2 秒 */

/* ---- 屏幕 ---- */
#define PW_VIEW_SCREEN_W 240
#define PW_VIEW_SCREEN_H 320

/* ---- 公共框架：标题 / 底栏 ---- */
#define PW_VIEW_TITLE_Y 2
#define PW_VIEW_TITLE_W 240
#define PW_VIEW_FOOT_Y  292
#define PW_VIEW_FOOT_W  232

/* ---- 卡片面板 ---- */
#define PW_VIEW_PANEL_X      12
#define PW_VIEW_PANEL_W      216
#define PW_VIEW_PANEL_RADIUS 16
#define PW_VIEW_LABEL_W      216 /* 面板内居中标签的宽度 */

/* ---- CARD 网格 ---- */
#define PW_VIEW_CARD_PANEL_Y  28
#define PW_VIEW_CARD_PANEL_H  230 /* 28..258，底栏 292 */
#define PW_VIEW_CARD_HEAD_Y   32  /* 列头 A..J */
/* B12:行号居中在 12..32,墨迹右缘最远 27.3(最宽数字 4,半宽 4.7);网格
 * 34..223,游标行条 34 起(行号到条 >= 6.7 px),首列最宽字符 W 墨迹左缘
 * 35.1(行号到首列 >= 7.8 px)——v1.3 曾把网格压到 26,行号墨迹越进行条。 */
#define PW_VIEW_CARD_ROWNUM_X 12  /* 行号 1..8，面板左缘（面板 x=12） */
#define PW_VIEW_CARD_ROWNUM_W 20  /* 行号标签宽度，文字居中 */
#define PW_VIEW_GRID_X0 34
#define PW_VIEW_GRID_Y0 48
#define PW_VIEW_CELL_W  18
#define PW_VIEW_CELL_H  23
#define PW_VIEW_CELL_PX 19
#define PW_VIEW_CELL_PY 25
#define PW_VIEW_GRID_W  (9 * PW_VIEW_CELL_PX + PW_VIEW_CELL_W) /* 189:34..223 */
#define PW_VIEW_BAR_RADIUS 8

/* ---- 行块（SITES / SETTINGS 列表） ---- */
#define PW_VIEW_ROW_RADIUS  10
#define PW_VIEW_LIST_Y0     30
#define PW_VIEW_ROW_STEP    32 /* SITES 行距：8 行 -> 30..282，面板 26..288 */
#define PW_VIEW_ROW_H       28
#define PW_VIEW_ROW_X       16
#define PW_VIEW_ROW_W       208
#define PW_VIEW_ROW_TEXT_X  24
#define PW_VIEW_ROW_TEXT_W  196
#define PW_VIEW_SET_STEP    36 /* SETTINGS 行距：6 行 -> 30..240，面板 26..254 */
#define PW_VIEW_SET_H       30

/* ---- 各屏面板（y / h；x、w 用 PW_VIEW_PANEL_*） ---- */
#define PW_VIEW_SITES_PANEL_Y   26
#define PW_VIEW_SITES_PANEL_H   262 /* 26..288 */
#define PW_VIEW_SET_PANEL_Y     26
#define PW_VIEW_SET_PANEL_H     228 /* 26..254 */
#define PW_VIEW_WIZ_PANEL_Y     60
#define PW_VIEW_WIZ_PANEL_H     104 /* 60..164 */
#define PW_VIEW_CONFIRM_PANEL_Y 100
#define PW_VIEW_CONFIRM_PANEL_H 96  /* 100..196 */
#define PW_VIEW_SEED_PANEL_Y    96
#define PW_VIEW_SEED_PANEL_H    120 /* 96..216 */
#define PW_VIEW_SEEDIN_PANEL_Y  42
#define PW_VIEW_SEEDIN_PANEL_H  148 /* 42..190 */
#define PW_VIEW_HELP_PANEL_Y    76
#define PW_VIEW_HELP_PANEL_H    132 /* 76..208 */
/* B8/N13:最宽说明行实测 219 px。面板 x=8、w=224 时第 2 行墨迹离面板左右
 * 边缘只剩 3 px 与 4 px,明显偏挤;加宽到 x=4、w=232(与底栏同宽)后,说明
 * 行标签仍是 x=8、宽 224,墨迹边距变成 7 px 与 8 px。 */
#define PW_VIEW_HELP_PANEL_X    4
#define PW_VIEW_HELP_PANEL_W    232
#define PW_VIEW_LINK_PANEL_Y    96
#define PW_VIEW_LINK_PANEL_H    124 /* 96..220 */
#define PW_VIEW_STORAGE_PANEL_Y 100
#define PW_VIEW_STORAGE_PANEL_H 96  /* 100..196 */

/* ---- PASS 显示屏 ---- */
#define PW_VIEW_PASS_PANEL_Y 64
#define PW_VIEW_PASS_PANEL_H 64
#define PW_VIEW_PASS_FIT_W   200 /* 大号密码字号自适应的宽度阈值 */
#define PW_VIEW_BAR_X 30
#define PW_VIEW_BAR_Y 144
#define PW_VIEW_BAR_W 180
#define PW_VIEW_BAR_H 4
#define PW_VIEW_REVEAL_ALERT_MS 2000u /* 剩余 <=2 秒：条与提示变 ALERT */

/* ---- 打字轮（WIZARD / SEEDIN 共用几何） ---- */
#define PW_VIEW_WHEEL_X0    29
#define PW_VIEW_WHEEL_STEP  26
#define PW_VIEW_WHEEL_W     24
#define PW_VIEW_WHEEL_H     30
#define PW_VIEW_WHEEL_RADIUS  6
#define PW_VIEW_WHEEL_BORDER  2 /* 中间槽框线宽度 */
#define PW_VIEW_WIZ_WHEEL_Y   118
#define PW_VIEW_SEEDIN_WHEEL_Y 150

/* ---- HELP 说明行：最宽一行实测 219 px；标签 224 宽（x=8），比加宽后的
 * HELP 面板（x=4、w=232）窄 8 px 居中，单行不折行且墨迹都落在面板内 ---- */
#define PW_VIEW_HELP_LABEL_W 224
#define PW_VIEW_HELP_Y0   84
#define PW_VIEW_HELP_STEP 30

/* ---- toast：CARD 圆角小块 + INK 文字 ---- */
#define PW_VIEW_TOAST_Y      250
#define PW_VIEW_TOAST_RADIUS 10
#define PW_VIEW_TOAST_PAD_H  12
#define PW_VIEW_TOAST_PAD_V  6
