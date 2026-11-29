#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* 240x320 版面常量、字宽与释义折行。词条卡、选择页、底栏都按这些数摆；
 * 主机测试用同一份数核每条词条、每句文案放不放得下。
 * 卡内坐标相对卡片内容区（边框内侧），单位像素。 */

#define SLANG_SCREEN_W 240
#define SLANG_SCREEN_H 320

#define SLANG_EM_16 16u
#define SLANG_EM_20 20u

/* 顶栏：左为「范围 · 位置/总数」，选择页上是「当前项 · N条」；右为电量 */
#define SLANG_TOP_Y 10
#define SLANG_TOP_LEFT_X 16
#define SLANG_TOP_LEFT_W 150
#define SLANG_TOP_RIGHT_EDGE 224
#define SLANG_TOP_RIGHT_W 80
/* 电量读数右对齐，实际墨迹不超过这个宽度（测试断言）；顶栏左侧按它留距 */
#define SLANG_BATTERY_INK_W 48

/* 词条卡 */
#define SLANG_CARD_X 12
#define SLANG_CARD_Y 40
#define SLANG_CARD_W 216
#define SLANG_CARD_H 212
#define SLANG_CARD_BORDER 1

#define SLANG_PAD_X 16
#define SLANG_TEXT_W 184

#define SLANG_TITLE_Y 24
#define SLANG_META_Y 60

/* 释义井：卡内挖出的一块深色区，让释义和词条分开 */
#define SLANG_WELL_X 7
#define SLANG_WELL_Y 92
#define SLANG_WELL_W 200
#define SLANG_WELL_H 68
#define SLANG_WELL_PAD_X 7
#define SLANG_GLOSS_W 184
#define SLANG_GLOSS_Y_ONE 24
#define SLANG_GLOSS_Y_TWO 14

/* 分类标签行：标签在左，有信息量的短评跟在右边 */
#define SLANG_CHIP_Y 176
#define SLANG_CHIP_H 24
#define SLANG_CHIP_PAD 8
#define SLANG_ROW_W 184
#define SLANG_ROW_GAP 10

/* 选择页（首字母 / 分类）：大字、说明、样例词条 */
#define SLANG_PICK_BIG_Y 52
#define SLANG_PICK_SUB_Y 96
#define SLANG_PICK_SAMPLES_Y 132

/* 底栏两行：上行是翻页提示或选择页提示，下行是长按提示 */
#define SLANG_HINT_X 16
#define SLANG_HINT1_Y 262
#define SLANG_HINT1_W 208
#define SLANG_HINT2_Y 292
#define SLANG_HINT2_W 208

/* 文楷位图字体的行盒与墨迹：16px 行高 20、20px 行高 25；汉字墨迹占行盒 0..18 / 0..22 */
#define SLANG_LINE_H_16 20
#define SLANG_LINE_H_20 25
#define SLANG_INK_H_16 19
#define SLANG_INK_H_20 23
#define SLANG_LINE_GAP 4

/* slang_view_wrap 能处理的最多码点数（释义上限 16） */
#define SLANG_WRAP_MAX_CP 24u

/* UTF-8 串的码点数 */
uint16_t slang_view_cp(const char *text);
/* 一个码点的步进宽度（像素），em_px 取 SLANG_EM_16 或 SLANG_EM_20：
 * ASCII 和 slang_font_metrics.h 列出的标点查真实步宽，其余码点按整字宽。 */
uint16_t slang_view_char_w(uint32_t code_point, uint16_t em_px);
/* UTF-8 串的像素宽 */
uint16_t slang_view_text_w(const char *text, uint16_t em_px);
/* 版面各文字带的墨迹不重叠、行距不小于 SLANG_LINE_GAP、不出屏时为 true */
bool slang_view_bands_ok(void);
/* 把一句释义按 16px 行宽折成最多两行：放得下就原样拷贝（返回 0）；放不下时在字符边界
 * 插入一个 '\n'（返回 1），优先在逗号、顿号、冒号后面断并让两行尽量等长，
 * 第二行不从收尾标点开始、第一行不在开头标点后断。
 * 找不到合规断点、码点数超限或 cap 不够时原样拷贝并返回 0；out 始终以 '\0' 结尾。 */
uint8_t slang_view_wrap(const char *text, uint16_t max_w, char *out, size_t cap);
