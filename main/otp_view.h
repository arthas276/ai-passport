#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Off-device UI arithmetic for the OTP app: list windowing, ring selection,
 * code-font tier picking, countdown math and code masking. Pure C, no LVGL or
 * ESP-IDF headers, so host tests exercise it without a device.
 *
 * This header is also the single source of truth for the v1.7 B+C screen
 * layout (240x320 portrait, pixel coordinates) and the night-blue palette;
 * otp_app.c only references the macros below, never magic numbers. */

#define OTP_VIEW_ROWS 6u /* 列表页可见行数（菜单页只用前 5 行） */

/* ---- 屏幕（竖屏 240x320；20px 字体行高见 otp_font_20.c） ---- */
#define OTP_VIEW_SCREEN_W 240
#define OTP_VIEW_SCREEN_H 320
#define OTP_VIEW_TEXT20_LINE_H 21u

/* ---- 家族夜航蓝 ---- */
#define OTP_VIEW_C_BG     0x1B263Bu /* 背景 */
#define OTP_VIEW_C_CARD   0x24344Du /* 卡片 */
#define OTP_VIEW_C_TRACK  0x3A4C6Eu /* 选中行底色、倒计时条轨道 */
#define OTP_VIEW_C_INK    0xEDEFF3u /* 主文字 */
#define OTP_VIEW_C_DIM    0x8D99AEu /* 次要文字、底栏提示 */
#define OTP_VIEW_C_ACCENT 0xFFD166u /* 强调、倒计时条填充 */
#define OTP_VIEW_C_ALERT  0xEE6C4Du /* 最后 5 秒、存储不可用 */

/* ---- 顶栏：左右两个标签 ---- */
#define OTP_VIEW_TOP_Y       12
#define OTP_VIEW_TOP_LEFT_X  12
#define OTP_VIEW_TOP_LEFT_W  160
#define OTP_VIEW_TOP_RIGHT_X 172
#define OTP_VIEW_TOP_RIGHT_W 56

/* ---- 卡片 ---- */
#define OTP_VIEW_CARD_X      12
#define OTP_VIEW_CARD_Y      40
#define OTP_VIEW_CARD_W      216
#define OTP_VIEW_CARD_H      212
#define OTP_VIEW_CARD_RADIUS 16

/* ---- 列表/菜单行：第 i 行（从 0 起） ---- */
#define OTP_VIEW_ROW_X       20
#define OTP_VIEW_ROW_Y0      48
#define OTP_VIEW_ROW_STEP    33
#define OTP_VIEW_ROW_W       200
#define OTP_VIEW_ROW_H       29
#define OTP_VIEW_ROW_RADIUS  10
#define OTP_VIEW_ROW_TEXT_X  28
#define OTP_VIEW_ROW_TEXT_DY 4
#define OTP_VIEW_ROW_TEXT_W  184

/* ---- 码表/核对卡片内部 ---- */
#define OTP_VIEW_NAME_X        16
#define OTP_VIEW_NAME_Y        54
#define OTP_VIEW_NAME_W        208
#define OTP_VIEW_CODE_X        20
#define OTP_VIEW_CODE_W        200
#define OTP_VIEW_CODE_Y_TOP    86  /* 48px 档大号码的标签顶部 */
#define OTP_VIEW_CODE_SLOT_H   35  /* otp_font_48 行高；小字号在此行槽内垂直居中 */
#define OTP_VIEW_TRACK_X       28
#define OTP_VIEW_TRACK_Y       144
#define OTP_VIEW_TRACK_W       184
#define OTP_VIEW_TRACK_H       8
#define OTP_VIEW_TRACK_RADIUS  4
#define OTP_VIEW_TRACK_FILL_MIN 4u /* remain>0 时填充块的最小宽度 */
#define OTP_VIEW_REMAIN_Y      162
#define OTP_VIEW_NEXT_Y        190
#define OTP_VIEW_PARAM_Y       218

/* ---- 通用页正文/说明（在卡片内） ---- */
#define OTP_VIEW_BODY_X     16
#define OTP_VIEW_BODY_Y     112
#define OTP_VIEW_BODY_W     208
#define OTP_VIEW_DETAIL_X   16
#define OTP_VIEW_DETAIL_Y   176
#define OTP_VIEW_DETAIL_W   208
/* 联机页验证码预览的账户名上限：11 个最宽字形 W 仅 198px <= 208px，截断后
 * 8+3 字符 <= 165px，恒定 1 行，加 \n + 验证码恒定 2 行 42px <= 64px。 */
#define OTP_VIEW_LINK_NAME_CHARS  11u
/* 手动录密钥页尾段窗口上限：L<=18 不截断至多 22 字节 2 行；L>=19 截断为
 * "..." + 末尾 19 字节，全长度 L=1..52 即便全 W 也恒定 <= 2 行 42px <= 64px。 */
#define OTP_VIEW_SECRET_WIN_CHARS 22u

/* ---- 底栏两行 ---- */
#define OTP_VIEW_HINT_X  4
#define OTP_VIEW_HINT_W  232
#define OTP_VIEW_HINT1_Y 262
#define OTP_VIEW_HINT2_Y 292

#define OTP_VIEW_LAST5_SEC 5u /* 剩余秒数 <= 该值时切换告警色 */

/* 列表窗口：在原来的首行 first 基础上保证 selected 可见，尽量不滚动。
 * count <= rows（或 count/rows 为 0）时恒返回 0；count 缩小后 first 被夹到
 * count - rows 以内；selected 越界时先夹回 count-1，不会崩溃。 */
unsigned otp_view_list_keep(unsigned first, unsigned count, unsigned selected, unsigned rows);

/* 环形移动：dir 为 +1 或 -1（其它值按 0 处理，保持不动）；count 为 0 返回 0。 */
unsigned otp_view_move(unsigned index, unsigned count, int dir);

/* 字号选择：widths 按从大到小排列，返回第一个 <= max_w 的下标；
 * 都放不下返回 n-1；n 为 0 返回 0。恰好等于 max_w 算放得下。 */
unsigned otp_view_first_fit(const unsigned *widths, unsigned n, unsigned max_w);

/* 剩余秒数是否进入最后 5 秒告警段（remain <= OTP_VIEW_LAST5_SEC）。 */
bool otp_view_last5(unsigned remain);

/* 倒计时条填充宽度：track_w * remain / period，remain > 0 时夹到至少 min_w；
 * remain 为 0 或 period 为 0 返回 0（空条），remain > period 按满条处理。
 * 与 otp_view_last5 一起构成码表页倒计时条的全部算术（S6：公式移进 view，
 * 让主机测试可以覆盖）。 */
unsigned otp_view_bar_width(unsigned remain, unsigned period, unsigned track_w, unsigned min_w);

/* 把分组后的码变成同样分组的圆点：数字换成 U+2022（UTF-8 三字节），空格
 * 原样保留，其它字符原样保留；cap 不足时按整字形截断且保证 NUL 结尾，
 * 返回写入的字节数（不含 NUL）；cap 为 0 时不写 out，返回 0。 */
size_t otp_view_mask_code(const char *grouped, char *out, size_t cap);

/* 纯 ASCII 短名头段截断（如联机页验证码预览账户名）：cap 为 0 或 out 为 NULL
 * 时不写 out 返回 0；text 为 NULL 按 "" 处理；len <= max_chars 且 len <= cap-1
 * 时原样拷贝；需要截断时令 limit = min(max_chars, cap-1)，limit >= 3 写前
 * limit-3 字节拼 "..."，limit < 3 写 limit 个 '.'，保证总长 <= limit 且 NUL
 * 结尾，返回写入字节数（不含 NUL）。 */
size_t otp_view_head_ellipsis(const char *text, size_t max_chars, char *out, size_t cap);

/* 纯 ASCII 尾段窗口截断（如手动录密钥页）：cap 为 0 或 out 为 NULL 时不写 out
 * 返回 0；text 为 NULL 按 "" 处理；len <= max_chars 且 len <= cap-1 时原样拷贝；
 * 需要截断时令 limit = min(max_chars, cap-1)，limit >= 3 写 "..." 拼末尾
 * limit-3 字节，limit < 3 写 limit 个 '.'，保证总长 <= limit 且 NUL 结尾，
 * 返回写入字节数（不含 NUL）。 */
size_t otp_view_tail_window(const char *text, size_t max_chars, char *out, size_t cap);
