#include "otp_app.h"

#include "otp_view.h"

#include "otp_ble.h"
#include "otp_power.h"
#include "otp_link.h"
#include "driver/usb_serial_jtag.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

LV_FONT_DECLARE(otp_font_20);
LV_FONT_DECLARE(otp_font_36);
LV_FONT_DECLARE(otp_font_40);
LV_FONT_DECLARE(otp_font_48);

/* 全量搜索校准的下界锚点:固件构建时刻(CMake 注入;无戳时退回 2024-01-01)。 */
#ifndef OTP_BUILD_UNIX
#define OTP_BUILD_UNIX 1704067200ULL
#endif

static const char *TAG = "otp";
static const char NAME_CHARS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789>";
static const char SECRET_CHARS[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZ234567";

static otp_app_t s_app;
static otp_power_t s_power;
static otp_account_t s_verify;      /* 待确认的新账号：验码页 OK 后才入库 */
static int8_t s_link_code_idx = -1; /* 联机页展示最后新增账号的当前码 */
static volatile bool s_link_open;
static TaskHandle_t s_link_task;
static char s_link_last[48];
static unsigned s_link_count;
/* 联机应答的锁外发送区:link_apply(持 LVGL 锁)只填写这些静态数据,真正的
 * 发送在放锁之后由 link_task 完成,期间不再访问 s_app。快照含明文密钥,
 * 发完立即清零。 */
static char s_link_reply[96];         /* 单行应答 / LIST、EXPORT 的结束行 */
static otp_store_t s_link_snapshot;   /* LIST/EXPORT 的账户库快照(.bss,约 1.7 KB) */
static otp_link_cmd_t s_link_pending; /* 待发多行操作;NONE 表示只有结束行 */
/* L8:蓝牙行的独立缓冲。link_task 的栈缓冲只拼 USB 半行,不再与
 * otp_ble_pop_line 共用,两条通道的行互不覆盖。 */
static char s_ble_line[OTP_LINK_LINE_MAX];
static lv_obj_t *s_screen;
static lv_timer_t *s_timer;
static QueueHandle_t s_keys;
static TaskHandle_t s_key_task;
static volatile bool s_ready;

/* v1.7 B+C 界面对象：build_screen() 一次性建好，render() 只改文字、显隐、
 * 颜色、位置、宽度，不销毁不新建。坐标全部来自 otp_view.h 的布局宏。 */
static lv_obj_t *s_top_l;                 /* 顶栏左：标题 / 账号 i/n */
static lv_obj_t *s_top_r;                 /* 顶栏右：电量 */
static lv_obj_t *s_card;                  /* 夜航蓝卡片 */
static lv_obj_t *s_row_blk[OTP_VIEW_ROWS]; /* 列表/菜单行底块 */
static lv_obj_t *s_row_txt[OTP_VIEW_ROWS]; /* 行内文字 */
static lv_obj_t *s_name;                  /* 码表：账户名 */
static lv_obj_t *s_param;                 /* 码表：非默认参数标签 */
static lv_obj_t *s_code;                  /* 码表：大号码（48/40/36px 自适应） */
static lv_obj_t *s_track;                 /* 倒计时条轨道 */
static lv_obj_t *s_fill;                  /* 倒计时条填充 */
static lv_obj_t *s_remain;                /* 「剩余 N 秒」 */
static lv_obj_t *s_next;                  /* 「下一个 …」 */
static lv_obj_t *s_body;                  /* 通用页正文 */
static lv_obj_t *s_detail;                /* 通用页说明 */
static lv_obj_t *s_hint1;                 /* 底栏第一行 */
static lv_obj_t *s_hint2;                 /* 底栏第二行 */

typedef struct {
    int button;
    int event;
} otp_key_t;

static void set_status(const char *text) {
    snprintf(s_app.status, sizeof(s_app.status), "%s", text ? text : "");
}

static int s_soc = -1;      /* 缓存电量读数:CW2017 走 I2C,不能每 250ms 读一次 */
static uint8_t s_soc_tick;

/* render() 在按键任务(4 KiB 栈)和 LVGL 定时器里都会跑:文本与缓存放静态区,
 * 全部在 bsp_lvgl_lock 内访问,不在栈上放大缓冲。 */
static char s_top_buf[24];
static char s_txt_buf[96];
static char s_secret_win[32];
_Static_assert(sizeof(s_secret_win) > OTP_VIEW_SECRET_WIN_CHARS, "s_secret_win too small");
static char s_detail_buf[40];
static char s_code_buf[32];
static char s_next_buf[32];
static char s_remain_buf[24];
static char s_param_buf[32];
static char s_code_plain[16];      /* 明文分组串:字号选择与比较的依据 */
static char s_fit_text[16];        /* 上次选字号用的串 */
static const lv_font_t *s_code_font; /* 上次给大号码设的字体 */
static unsigned s_fill_w;          /* 上次倒计时填充宽度 */
static char s_row_raw[OTP_VIEW_ROWS][32]; /* 行文本缓存:LV_LABEL_LONG_DOT 会原地改写 label->text 尾段 */
_Static_assert(sizeof(s_row_raw[0]) > OTP_NAME_MAX, "s_row_raw too small");

/* 大号码字号候选,从大到小;宽度由 lv_text_get_size 实测后交给
 * otp_view_first_fit 挑第一个放得下的档位。lv_text_get_size 按每个字形的
 * 完整步进计宽(LVGL 9.5 lv_font_fmt_txt.c: adv = (adv_w + 8) >> 4),
 * 在 OTP_VIEW_CODE_W=200px 下的真实档位:6 位 6*29+17=191<=200 用 48px;
 * 7 位 48px 档 7*29+17=220>200,40px 档 7*24+14=182 用 40px;8 位 40px 档
 * 8*24+14=206>200,36px 档 8*22+13=189 用 36px。(29/17、24/14、22/13 分别
 * 是 48/40/36px 档数字、空格的步进像素) */
static const lv_font_t *const CODE_FONTS[] = {&otp_font_48, &otp_font_40, &otp_font_36};

/* 当前码/下一码按 (账户指针, now 秒) 缓存:tick 每 250ms 重绘最多每秒算一次
 * 当前码、一次下一码。切账户或联机指令改库后置 account=NULL 作废。 */
static struct {
    const otp_account_t *account;
    uint64_t now;
    bool cur_ok;
    bool next_ok;
    unsigned remain;
    char cur[OTP_CODE_MAX + 1u];
    char nxt[OTP_CODE_MAX + 1u];
} s_code_cache;

static void ui_show(lv_obj_t *obj, bool show_it) {
    if (show_it) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static void set_label_text(lv_obj_t *label, const char *text) {
    const char *cur = lv_label_get_text(label);
    if (cur && strcmp(cur, text) == 0) return;
    lv_label_set_text(label, text);
}

static void set_label_color(lv_obj_t *label, uint32_t hex) {
    if (lv_color_eq(lv_obj_get_style_text_color(label, LV_PART_MAIN), lv_color_hex(hex))) return;
    lv_obj_set_style_text_color(label, lv_color_hex(hex), LV_PART_MAIN);
}

/* 面板底色:hex 为 0 表示透明。只在变化时写样式,避免无谓刷新。 */
static void set_panel_fill(lv_obj_t *panel, uint32_t hex) {
    lv_opa_t want = hex ? LV_OPA_COVER : LV_OPA_TRANSP;
    if (lv_obj_get_style_bg_opa(panel, LV_PART_MAIN) != want) {
        lv_obj_set_style_bg_opa(panel, want, LV_PART_MAIN);
    }
    if (hex && !lv_color_eq(lv_obj_get_style_bg_color(panel, LV_PART_MAIN), lv_color_hex(hex))) {
        lv_obj_set_style_bg_color(panel, lv_color_hex(hex), LV_PART_MAIN);
    }
}

/* 工厂函数创建的对象默认可见(B1):常显对象(顶栏、卡片、底栏提示)创建即可
 * 见;按页显隐的三组在 build_screen 建完所有对象后统一藏一次,之后由各页的
 * render 决定。 */
static lv_obj_t *add_label(lv_obj_t *parent, int32_t x, int32_t y, int32_t w,
                           const lv_font_t *font, uint32_t color, lv_text_align_t align) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_align(label, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_obj_set_style_text_align(label, align, LV_PART_MAIN);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    return label;
}

/* 无内边距、不可滚动、不描边的圆角色块;fill 为 0 表示透明。 */
static lv_obj_t *add_panel(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                           int32_t radius, uint32_t fill) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_align(obj, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, LV_PART_MAIN);
    lv_obj_set_style_pad_all(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_border_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_shadow_width(obj, 0, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(obj, fill ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
    if (fill) lv_obj_set_style_bg_color(obj, lv_color_hex(fill), LV_PART_MAIN);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static void battery_refresh(void) {
    if (s_app.battery_ok) s_soc = bsp_battery_soc();
}

static void render_battery(char *out, size_t cap) {
    if (!s_app.battery_ok || s_soc < 0) snprintf(out, cap, "--");
    else snprintf(out, cap, "%d%%", s_soc);
}

static void render_top_left(const char *text) {
    set_label_text(s_top_l, text);
}

static void render_top_right(void) {
    char battery[8];
    render_battery(battery, sizeof(battery));
    set_label_text(s_top_r, battery);
}

static void render_hints(const char *first, const char *second) {
    set_label_text(s_hint1, first);
    set_label_text(s_hint2, second);
}

static void show_rows(bool show) {
    for (unsigned row = 0; row < OTP_VIEW_ROWS; ++row) {
        ui_show(s_row_blk[row], show);
        ui_show(s_row_txt[row], show);
    }
}

static void show_code_card(bool show) {
    ui_show(s_name, show);
    if (!show) ui_show(s_param, false); /* S1:显隐只由 render_param 决定,这里只藏不放 */
    ui_show(s_code, show);
    ui_show(s_track, show);
    ui_show(s_fill, show);
    ui_show(s_remain, show);
    ui_show(s_next, show);
}

static void show_generic(bool show) {
    ui_show(s_body, show);
    ui_show(s_detail, show);
}

/* 高亮一行:选中行底块 C_TRACK + 文字 C_INK,未选中行透明底 + 文字 C_DIM。 */
static void render_row(unsigned row, const char *text, bool selected) {
    if (s_row_raw[row][0] == '\0' || strcmp(s_row_raw[row], text) != 0) {
        snprintf(s_row_raw[row], sizeof(s_row_raw[row]), "%s", text);
        lv_label_set_text(s_row_txt[row], text);
    }
    set_label_color(s_row_txt[row], selected ? OTP_VIEW_C_INK : OTP_VIEW_C_DIM);
    set_panel_fill(s_row_blk[row], selected ? OTP_VIEW_C_TRACK : 0u);
}

static void render_list(void) {
    unsigned count = s_app.store.count;
    show_code_card(false);
    if (s_app.storage_ok && count > 0u) {
        s_app.list_first = (uint8_t)otp_view_list_keep(s_app.list_first, count,
                                                       s_app.selected, OTP_VIEW_ROWS);
        snprintf(s_top_buf, sizeof(s_top_buf), "账号 %u/%u",
                 (unsigned)(s_app.selected + 1u), count);
        render_top_left(s_top_buf);
        show_generic(false);
        for (unsigned row = 0; row < OTP_VIEW_ROWS; ++row) {
            unsigned idx = (unsigned)s_app.list_first + row;
            bool in_range = idx < count;
            ui_show(s_row_blk[row], in_range);
            ui_show(s_row_txt[row], in_range);
            if (in_range) {
                render_row(row, s_app.store.accounts[idx].name, idx == s_app.selected);
            }
        }
        render_hints("上下选择  OK查看", "长按OK菜单  长按下联机");
    } else {
        bool storage_broken = !s_app.storage_ok;
        render_top_left("离线验证码");
        show_rows(false);
        show_generic(true);
        set_label_text(s_body, storage_broken ? "存储不可用" : "空列表");
        set_label_color(s_body, storage_broken ? OTP_VIEW_C_ALERT : OTP_VIEW_C_INK);
        set_label_text(s_detail, storage_broken ? "原数据无法读取" : "OK 打开设置新增");
        render_hints(storage_broken ? "OK重建存储" : "OK打开设置", "长按下联机");
    }
    render_top_right();
}

static const char *const MENU_ITEMS[] = {"新增账号", "设置时间", "时间微调", "删除账号", "电脑联机"};

static void render_menu(void) {
    render_top_left("设置");
    show_generic(false);
    show_code_card(false);
    for (unsigned row = 0; row < OTP_VIEW_ROWS; ++row) {
        bool in_range = row < (unsigned)OTP_MENU_COUNT;
        ui_show(s_row_blk[row], in_range);
        ui_show(s_row_txt[row], in_range);
        if (in_range) {
            render_row(row, MENU_ITEMS[row], row == (unsigned)s_app.menu_item);
        }
    }
    render_hints("上下选择  OK进入", "长按OK 返回");
    render_top_right();
}

static void refresh_code_cache(const otp_account_t *account, uint64_t now) {
    if (s_code_cache.account == account && s_code_cache.now == now) return;
    memset(&s_code_cache, 0, sizeof(s_code_cache));
    s_code_cache.account = account;
    s_code_cache.now = now;
    s_code_cache.cur_ok =
        otp_totp(account, now, s_code_cache.cur, &s_code_cache.remain) == OTP_OK;
    s_code_cache.next_ok = s_code_cache.cur_ok &&
        otp_totp(account, now + s_code_cache.remain, s_code_cache.nxt, NULL) == OTP_OK;
}

static const lv_font_t *pick_code_font(const char *text) {
    unsigned widths[3];
    lv_point_t size;
    for (unsigned i = 0u; i < 3u; ++i) {
        lv_text_get_size(&size, text, CODE_FONTS[i], 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        widths[i] = (unsigned)size.x;
    }
    return CODE_FONTS[otp_view_first_fit(widths, 3u, OTP_VIEW_CODE_W)];
}

/* 参数标签:非默认参数才显示,段间一个空格。snprintf 返回"应有长度",可能
 * 超过缓冲大小,所以每段拼完立刻把 len 夹回 sizeof-1,再做下一段。 */
static void render_param(const otp_account_t *account) {
    size_t len = 0u;
    s_param_buf[0] = '\0';
    if (account->alg != (uint8_t)OTP_ALG_SHA1) {
        len = (size_t)snprintf(s_param_buf, sizeof(s_param_buf), "%s",
                               otp_alg_name((otp_alg_t)account->alg));
        if (len >= sizeof(s_param_buf)) len = sizeof(s_param_buf) - 1u;
    }
    if (account->digits != (uint8_t)OTP_DIGITS) {
        len += (size_t)snprintf(s_param_buf + len, sizeof(s_param_buf) - len, "%s%u位",
                                len ? " " : "", (unsigned)account->digits);
        if (len >= sizeof(s_param_buf)) len = sizeof(s_param_buf) - 1u;
    }
    if (account->period != (uint8_t)OTP_PERIOD_SEC) {
        len += (size_t)snprintf(s_param_buf + len, sizeof(s_param_buf) - len, "%s%u秒",
                                len ? " " : "", (unsigned)account->period);
        if (len >= sizeof(s_param_buf)) len = sizeof(s_param_buf) - 1u;
    }
    ui_show(s_param, len != 0u);
    set_label_text(s_param, s_param_buf);
}

/* 码表卡片正文:码表页与核对页共用。masked 时大号码画圆点(同一字号),
 * 下一码行留空;倒计时条与剩余秒数照常。未校时大号码留空。 */
static void render_code_card(const otp_account_t *account, bool masked) {
    set_label_text(s_name, account->name);
    render_param(account);

    bool have_code = false;
    unsigned remain = 0u;
    if (!s_app.store.clock_ready) {
        s_code_plain[0] = '\0';
        set_label_text(s_remain, "未校正时间");
    } else {
        refresh_code_cache(account, otp_store_now(&s_app.store));
        if (!s_code_cache.cur_ok) {
            s_code_plain[0] = '\0';
            set_label_text(s_remain, "无法计算");
        } else {
            remain = s_code_cache.remain;
            otp_code_group(s_code_cache.cur, s_code_plain, sizeof(s_code_plain));
            snprintf(s_remain_buf, sizeof(s_remain_buf), "剩余 %u 秒", remain);
            set_label_text(s_remain, s_remain_buf);
            have_code = true;
        }
    }

    /* 倒计时条:宽度算术在 otp_view(S6),最后 5 秒告警色。 */
    bool alert = have_code && otp_view_last5(remain);
    unsigned fill_w = have_code ? otp_view_bar_width(remain, account->period,
                                                     OTP_VIEW_TRACK_W,
                                                     OTP_VIEW_TRACK_FILL_MIN)
                                : 0u;
    if (fill_w != s_fill_w) {
        s_fill_w = fill_w;
        lv_obj_set_width(s_fill, (int32_t)fill_w);
    }
    set_panel_fill(s_fill, alert ? OTP_VIEW_C_ALERT : OTP_VIEW_C_ACCENT);
    set_label_color(s_remain, alert ? OTP_VIEW_C_ALERT : OTP_VIEW_C_INK);

    /* 字号按明文分组串选;遮码圆点串更窄,沿用同一字号。只有字号变化才切换
     * 字体并按 35px 行槽垂直居中。 */
    if (s_code_font == NULL || strcmp(s_code_plain, s_fit_text) != 0) {
        snprintf(s_fit_text, sizeof(s_fit_text), "%s", s_code_plain);
        s_code_font = pick_code_font(s_fit_text);
        lv_obj_set_style_text_font(s_code, s_code_font, LV_PART_MAIN);
        int32_t y = (int32_t)OTP_VIEW_CODE_Y_TOP +
                    ((int32_t)OTP_VIEW_CODE_SLOT_H - (int32_t)s_code_font->line_height) / 2;
        lv_obj_align(s_code, LV_ALIGN_TOP_LEFT, OTP_VIEW_CODE_X, y);
    }
    if (have_code && masked) {
        (void)otp_view_mask_code(s_code_plain, s_code_buf, sizeof(s_code_buf));
        set_label_text(s_code, s_code_buf);
    } else {
        set_label_text(s_code, have_code ? s_code_plain : "");
    }
    if (have_code && !masked && s_code_cache.next_ok) {
        /* 下一码:对 now + remain 的下一窗口再算一次,经 otp_code_group 分组。 */
        snprintf(s_next_buf, sizeof(s_next_buf), "下一个 %s", s_code_cache.nxt);
        set_label_text(s_next, s_next_buf);
    } else {
        set_label_text(s_next, "");
    }
}

static void render_code(void) {
    if (s_app.selected >= s_app.store.count) {
        s_app.screen = OTP_SCREEN_LIST;
        render_list();
        return;
    }
    snprintf(s_top_buf, sizeof(s_top_buf), "%u/%u",
             (unsigned)(s_app.selected + 1u), (unsigned)s_app.store.count);
    render_top_left(s_top_buf);
    show_rows(false);
    show_generic(false);
    show_code_card(true);
    render_code_card(&s_app.store.accounts[s_app.selected], s_app.code_masked);
    render_hints(s_app.code_masked ? "上下切换  OK显示" : "上下切换  OK遮码",
                 "长按OK返回  长按下联机");
    render_top_right();
}

static void render_verify(void) {
    show_rows(false);
    show_generic(false);
    show_code_card(true);
    render_top_left(""); /* 名称已在卡片内，顶栏左留空避免重复 */
    render_code_card(&s_verify, false);
    render_hints("OK保存", "长按取消");
    render_top_right();
}

/* 通用页:标题进顶栏左,正文/说明进卡片(y=112/176),底栏两行按键提示。 */
static void render_generic_page(const char *title, const char *body, const char *detail,
                                const char *hint1, const char *hint2, uint32_t body_color) {
    render_top_left(title);
    show_rows(false);
    show_code_card(false);
    show_generic(true);
    set_label_text(s_body, body);
    set_label_color(s_body, body_color);
    set_label_text(s_detail, detail);
    render_hints(hint1, hint2);
    render_top_right();
}

static void render_editor(bool secret) {
    const char *body = "-";
    if (secret) {
        otp_base32_group(s_app.secret, s_txt_buf, sizeof(s_txt_buf));
        if (s_txt_buf[0]) {
            (void)otp_view_tail_window(s_txt_buf, OTP_VIEW_SECRET_WIN_CHARS,
                                       s_secret_win, sizeof(s_secret_win));
            body = s_secret_win;
        }
    } else if (s_app.name[0]) {
        body = s_app.name;
    }
    char current = secret ? SECRET_CHARS[s_app.cursor] : NAME_CHARS[s_app.cursor];
    snprintf(s_detail_buf, sizeof(s_detail_buf), "当前字符 %c", current);
    render_generic_page(secret ? "输入密钥" : "输入名称", body, s_detail_buf,
                        "OK添加", secret ? "长按OK保存 长按上取消" : ">完成 长按上取消",
                        OTP_VIEW_C_INK);
}

static void render_clock(void) {
    /* 全量搜索期间 search_progress 会直接把「校验 N%」写进说明标签。 */
    render_generic_page("设置时间", s_app.pending_code, "输入另一设备验证码",
                        "OK下一位", "长按校验 长按上取消", OTP_VIEW_C_INK);
}

static void render_adjust(void) {
    if (!s_app.store.clock_ready) {
        render_generic_page("时间微调", "未校正时间", "先用 设置时间 校准",
                            "长按返回", "", OTP_VIEW_C_INK);
        return;
    }
    time_t now = (time_t)otp_store_now(&s_app.store);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    snprintf(s_txt_buf, sizeof(s_txt_buf), "%02u:%02u:%02u",
             (unsigned)tm_now.tm_hour, (unsigned)tm_now.tm_min, (unsigned)tm_now.tm_sec);
    snprintf(s_detail_buf, sizeof(s_detail_buf), "偏移 %+d 秒", (int)s_app.adjust_offset);
    render_generic_page("时间微调", s_txt_buf, s_detail_buf, "OK应用", "长按取消", OTP_VIEW_C_INK);
}

static void render_confirm(void) {
    render_generic_page("确认删除",
                        s_app.store.count ? s_app.store.accounts[s_app.selected].name : "空列表",
                        "删除后不可恢复", "OK确认", "长按取消", OTP_VIEW_C_INK);
}

static void render_link(void) {
    const char *body = s_link_count ? "USB 已开启" : "USB 已开启\n等待指令";
    const char *detail = s_link_last[0] ? s_link_last : "ADD/TIME/DEL/LIST";
    if (s_link_code_idx >= 0 && s_link_code_idx < (int8_t)s_app.store.count &&
        s_app.store.clock_ready) {
        const otp_account_t *account = &s_app.store.accounts[s_link_code_idx];
        refresh_code_cache(account, otp_store_now(&s_app.store));
        if (s_code_cache.cur_ok) {
            char short_name[16];
            _Static_assert(sizeof(short_name) > OTP_VIEW_LINK_NAME_CHARS, "short_name too small");
            otp_code_group(s_code_cache.cur, s_code_plain, sizeof(s_code_plain));
            (void)otp_view_head_ellipsis(account->name, OTP_VIEW_LINK_NAME_CHARS,
                                         short_name, sizeof(short_name));
            snprintf(s_txt_buf, sizeof(s_txt_buf), "%s\n%s", short_name, s_code_plain);
            body = s_txt_buf;
            snprintf(s_detail_buf, sizeof(s_detail_buf), "剩余 %u 秒", s_code_cache.remain);
            detail = s_detail_buf;
        }
    }
    render_generic_page("电脑联机", body, detail, "任意键关闭", "", OTP_VIEW_C_INK);
}

static void render_error(void) {
    render_generic_page("无法继续", s_app.status[0] ? s_app.status : "错误",
                        "", "长按返回", "", OTP_VIEW_C_INK);
}

static void render_rebuild(void) {
    /* 重建现在是两级:任何一次失败都可能落到整分区擦除(蓝牙配对一并清除),
     * 确认页统一按最坏情况提示,不再按启动时的错误类型区分文案。 */
    render_generic_page("重建存储", "账户将被清空",
                        "原数据无法恢复\n配对可能一并清除",
                        "OK确认", "长按取消", OTP_VIEW_C_INK);
}

static void render(void) {
    if (!s_screen) return;
    switch (s_app.screen) {
    case OTP_SCREEN_CODE: render_code(); break;
    case OTP_SCREEN_LINK: render_link(); break;
    case OTP_SCREEN_MENU: render_menu(); break;
    case OTP_SCREEN_NAME: render_editor(false); break;
    case OTP_SCREEN_SECRET: render_editor(true); break;
    case OTP_SCREEN_CLOCK: render_clock(); break;
    case OTP_SCREEN_ADJUST: render_adjust(); break;
    case OTP_SCREEN_CONFIRM: render_confirm(); break;
    case OTP_SCREEN_VERIFY: render_verify(); break;
    case OTP_SCREEN_ERROR: render_error(); break;
    case OTP_SCREEN_REBUILD: render_rebuild(); break;
    case OTP_SCREEN_LIST:
    default: render_list(); break;
    }
}

static void build_screen(void) {
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(OTP_VIEW_C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, LV_PART_MAIN);

    s_top_l = add_label(s_screen, OTP_VIEW_TOP_LEFT_X, OTP_VIEW_TOP_Y, OTP_VIEW_TOP_LEFT_W,
                        &otp_font_20, OTP_VIEW_C_INK, LV_TEXT_ALIGN_LEFT);
    s_top_r = add_label(s_screen, OTP_VIEW_TOP_RIGHT_X, OTP_VIEW_TOP_Y, OTP_VIEW_TOP_RIGHT_W,
                        &otp_font_20, OTP_VIEW_C_DIM, LV_TEXT_ALIGN_RIGHT);
    s_card = add_panel(s_screen, OTP_VIEW_CARD_X, OTP_VIEW_CARD_Y, OTP_VIEW_CARD_W,
                       OTP_VIEW_CARD_H, OTP_VIEW_CARD_RADIUS, OTP_VIEW_C_CARD);
    for (unsigned row = 0; row < OTP_VIEW_ROWS; ++row) {
        int32_t y = (int32_t)(OTP_VIEW_ROW_Y0 + row * OTP_VIEW_ROW_STEP);
        s_row_blk[row] = add_panel(s_screen, OTP_VIEW_ROW_X, y, OTP_VIEW_ROW_W,
                                   OTP_VIEW_ROW_H, OTP_VIEW_ROW_RADIUS, 0);
        s_row_txt[row] = add_label(s_screen, OTP_VIEW_ROW_TEXT_X, y + OTP_VIEW_ROW_TEXT_DY,
                                   OTP_VIEW_ROW_TEXT_W, &otp_font_20, OTP_VIEW_C_DIM,
                                   LV_TEXT_ALIGN_LEFT);
        lv_obj_set_height(s_row_txt[row], OTP_VIEW_TEXT20_LINE_H);
        lv_obj_set_style_pad_all(s_row_txt[row], 0, LV_PART_MAIN);
        lv_label_set_long_mode(s_row_txt[row], LV_LABEL_LONG_DOT);
    }
    s_name = add_label(s_screen, OTP_VIEW_NAME_X, OTP_VIEW_NAME_Y, OTP_VIEW_NAME_W,
                       &otp_font_20, OTP_VIEW_C_INK, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_name, LV_LABEL_LONG_SCROLL_CIRCULAR);
    s_param = add_label(s_screen, OTP_VIEW_NAME_X, OTP_VIEW_PARAM_Y, OTP_VIEW_NAME_W,
                        &otp_font_20, OTP_VIEW_C_DIM, LV_TEXT_ALIGN_CENTER);
    s_code = add_label(s_screen, OTP_VIEW_CODE_X, OTP_VIEW_CODE_Y_TOP, OTP_VIEW_CODE_W,
                       &otp_font_48, OTP_VIEW_C_INK, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_code, LV_LABEL_LONG_CLIP);
    s_track = add_panel(s_screen, OTP_VIEW_TRACK_X, OTP_VIEW_TRACK_Y, OTP_VIEW_TRACK_W,
                        OTP_VIEW_TRACK_H, OTP_VIEW_TRACK_RADIUS, OTP_VIEW_C_TRACK);
    s_fill = add_panel(s_screen, OTP_VIEW_TRACK_X, OTP_VIEW_TRACK_Y, 0,
                       OTP_VIEW_TRACK_H, OTP_VIEW_TRACK_RADIUS, OTP_VIEW_C_ACCENT);
    s_remain = add_label(s_screen, OTP_VIEW_NAME_X, OTP_VIEW_REMAIN_Y, OTP_VIEW_NAME_W,
                         &otp_font_20, OTP_VIEW_C_INK, LV_TEXT_ALIGN_CENTER);
    s_next = add_label(s_screen, OTP_VIEW_NAME_X, OTP_VIEW_NEXT_Y, OTP_VIEW_NAME_W,
                       &otp_font_20, OTP_VIEW_C_DIM, LV_TEXT_ALIGN_CENTER);
    s_body = add_label(s_screen, OTP_VIEW_BODY_X, OTP_VIEW_BODY_Y, OTP_VIEW_BODY_W,
                       &otp_font_20, OTP_VIEW_C_INK, LV_TEXT_ALIGN_CENTER);
    s_detail = add_label(s_screen, OTP_VIEW_DETAIL_X, OTP_VIEW_DETAIL_Y, OTP_VIEW_DETAIL_W,
                         &otp_font_20, OTP_VIEW_C_ACCENT, LV_TEXT_ALIGN_CENTER);
    s_hint1 = add_label(s_screen, OTP_VIEW_HINT_X, OTP_VIEW_HINT1_Y, OTP_VIEW_HINT_W,
                        &otp_font_20, OTP_VIEW_C_DIM, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_hint1, LV_LABEL_LONG_SCROLL_CIRCULAR);
    s_hint2 = add_label(s_screen, OTP_VIEW_HINT_X, OTP_VIEW_HINT2_Y, OTP_VIEW_HINT_W,
                        &otp_font_20, OTP_VIEW_C_DIM, LV_TEXT_ALIGN_CENTER);
    lv_label_set_long_mode(s_hint2, LV_LABEL_LONG_SCROLL_CIRCULAR);

    s_code_font = NULL;
    s_fill_w = 0xFFFFFFFFu;
    s_fit_text[0] = '\0';
    s_code_plain[0] = '\0';
    memset(s_row_raw, 0, sizeof(s_row_raw));
    /* B1:工厂对象默认可见,常显的顶栏/卡片/底栏提示创建即可见;按页显隐的
     * 三组在这里先统一藏起,再交给首次 render() 决定。 */
    show_rows(false);
    show_code_card(false);
    show_generic(false);
    render();
    lv_screen_load(s_screen);
}

static void clear_draft(void) {
    memset(s_app.name, 0, sizeof(s_app.name));
    memset(s_app.secret, 0, sizeof(s_app.secret));
    /* 校时页参照列表里当前选中的账户：输入位数与其位数一致。无账号时按 6 位。 */
    uint8_t ref = s_app.selected < s_app.store.count ? s_app.selected : 0u;
    unsigned digits = s_app.store.count ? s_app.store.accounts[ref].digits : OTP_DIGITS;
    if (digits < OTP_DIGITS || digits > OTP_CODE_MAX) digits = OTP_DIGITS;
    s_app.pending_digits = (uint8_t)digits;
    memset(s_app.pending_code, '0', digits);
    s_app.pending_code[digits] = '\0';
    s_app.name_len = 0;
    s_app.secret_len = 0;
    s_app.cursor = 0;
}

static void open_error_to(const char *text, otp_screen_t back) {
    s_app.return_screen = back;
    s_app.screen = OTP_SCREEN_ERROR;
    set_status(text);
}

/* 原语义:记住进错页前的页面;已在错误页再进错误页则退回列表页。 */
static void open_error(const char *text) {
    open_error_to(text, s_app.screen == OTP_SCREEN_ERROR ? OTP_SCREEN_LIST : s_app.screen);
}

static bool store_name_free(const char *name) {
    for (uint8_t i = 0u; i < s_app.store.count; i++) {
        if (strcmp(s_app.store.accounts[i].name, name) == 0) return false;
    }
    return true;
}

/* 所有写库操作统一走「静态副本上改动并落盘,成功才替换内存库」:任何一步失败
 * 都清零副本、内存库保持原样,不会出现保存失败后内存与闪存不一致的半更新
 * (联机 ADD 改了内存库才保存、联机 DEL 先删后存、确认删除忽略保存结果)。 */
typedef enum {
    STORE_WRITE_OK = 0,
    STORE_WRITE_EDIT, /* 改动被拒(已满/名称重复/无此账号),原因见 *edit_status */
    STORE_WRITE_SAVE, /* otp_store_save 失败 */
} store_write_t;

/* edit 在副本上改动,返回 OTP_OK 表示改动完成;ctx 传回调所需的数据。只在
 * LVGL 锁内调用(按键任务/联机任务持锁互斥);成功替换内存库后作废码缓存
 * (账户指针不变但内容已变)。副本放函数级静态存储,不在 4 KiB 栈上放大。 */
static store_write_t store_write(otp_status_t (*edit)(otp_store_t *stage, void *ctx),
                                 void *ctx, otp_status_t *edit_status) {
    static otp_store_t stage; /* 只在 LVGL 锁内使用,用完即清零 */
    otp_status_t st = OTP_OK;
    stage = s_app.store;
    if (edit) st = edit(&stage, ctx);
    if (edit_status) *edit_status = st;
    if (st != OTP_OK || otp_store_save(&stage) != ESP_OK) {
        memset(&stage, 0, sizeof(stage));
        return st != OTP_OK ? STORE_WRITE_EDIT : STORE_WRITE_SAVE;
    }
    s_app.store = stage;
    memset(&stage, 0, sizeof(stage));
    s_code_cache.account = NULL;
    return STORE_WRITE_OK;
}

static otp_status_t stage_add_account(otp_store_t *stage, void *ctx) {
    return otp_store_add(stage, (const otp_account_t *)ctx);
}

static otp_status_t stage_set_clock(otp_store_t *stage, void *ctx) {
    otp_store_set_clock(stage, *(uint64_t *)ctx);
    return OTP_OK;
}

/* L1:统一的时间提交点。otp_store_set_clock 内部会 settimeofday,直接走
 * store_write 的话落盘失败时系统时间已经被改走。这里先记住旧时间,落盘
 * 失败就把系统时间拨回去,内存库保持原样(store_write 的契约),返回 false。 */
static bool commit_clock(uint64_t unix_sec) {
    struct timeval old_tv;
    gettimeofday(&old_tv, NULL);
    if (store_write(stage_set_clock, &unix_sec, NULL) != STORE_WRITE_OK) {
        settimeofday(&old_tv, NULL);
        return false;
    }
    return true;
}

static otp_status_t stage_remove_index(otp_store_t *stage, void *ctx) {
    return otp_store_remove(stage, *(uint8_t *)ctx);
}

static otp_status_t stage_remove_name(otp_store_t *stage, void *ctx) {
    const char *name = (const char *)ctx;
    for (uint8_t i = 0u; i < stage->count; i++) {
        if (strcmp(stage->accounts[i].name, name) == 0) {
            return otp_store_remove(stage, i);
        }
    }
    return OTP_ERR_EMPTY; /* 无此账号 */
}

static bool commit_verify(void) {
    /* 存储不可用时不入库不保存,账户库保持原样(空库覆盖旧数据比录入失败更糟)。 */
    if (!s_app.storage_ok) {
        open_error_to("存储不可用", OTP_SCREEN_MENU);
        return false;
    }
    otp_status_t st = OTP_OK;
    store_write_t wr = store_write(stage_add_account, &s_verify, &st);
    if (wr == STORE_WRITE_EDIT) {
        if (st == OTP_ERR_FULL) open_error_to("已满", OTP_SCREEN_MENU);
        else open_error("名称重复"); /* 回进错页前的页面(密钥/核对页),可改后重试 */
        return false;
    }
    if (wr == STORE_WRITE_SAVE) {
        open_error_to("保存失败", OTP_SCREEN_MENU);
        return false;
    }
    s_app.selected = (uint8_t)(s_app.store.count - 1u);
    memset(&s_verify, 0, sizeof(s_verify));
    clear_draft();
    s_app.screen = OTP_SCREEN_LIST;
    return true;
}

static bool finish_account(void) {
    /* S2:本函数可能改写 s_verify(指针不变、内容变),先作废码缓存,避免
     * 同一秒内复用上一个待核对账号的旧码。 */
    s_code_cache.account = NULL;
    /* 按键录入没有算法选择入口：固定 SHA1、6 位、30 秒（与 v1.6 一致）。 */
    otp_status_t status = otp_account_set(&s_verify, s_app.name, s_app.secret,
                                          OTP_ALG_SHA1, OTP_DIGITS, OTP_PERIOD_SEC);
    if (status != OTP_OK) {
        memset(&s_verify, 0, sizeof(s_verify));
        open_error("格式错误"); /* 回密钥页可改后重试 */
        return false;
    }
    if (s_app.store.count >= OTP_STORE_MAX) {
        memset(&s_verify, 0, sizeof(s_verify));
        open_error_to("已满", OTP_SCREEN_MENU);
        return false;
    }
    if (!store_name_free(s_verify.name)) {
        memset(&s_verify, 0, sizeof(s_verify));
        open_error("名称重复"); /* 回密钥页改名重试 */
        return false;
    }
    if (!s_app.store.clock_ready) {
        /* 无时基时无法当场生成验证码，维持旧行为直接入库。 */
        return commit_verify();
    }
    clear_draft();
    s_app.screen = OTP_SCREEN_VERIFY;
    return true;
}

static bool clock_candidate_matches(const otp_account_t *account, uint64_t unix_sec) {
    char code[OTP_CODE_MAX + 1u];
    return otp_totp(account, unix_sec, code, NULL) == OTP_OK &&
           otp_code_equal(code, s_app.pending_code, account->digits);
}

static void search_progress(uint64_t done, uint64_t total) {
    lv_label_set_text_fmt(s_detail, "校验 %u%%",
                          total ? (unsigned)(done * 100u / total) : 100u);
    lv_refr_now(NULL);
}

static bool accept_clock(uint64_t unix_sec) {
    if (!s_app.storage_ok) {
        open_error_to("存储不可用", OTP_SCREEN_MENU);
        return false;
    }
    if (!commit_clock(unix_sec)) {
        open_error_to("保存失败", OTP_SCREEN_MENU);
        return false;
    }
    s_app.screen = OTP_SCREEN_CODE;
    return true;
}

/* 校准:输入另一台可信设备当前显示的验证码(位数跟随参照账户 = 列表当前
 * 选中的 accounts[s_app.selected]),找到匹配的计数窗口即写入系统时间。命中的
 * 候选在 30 秒格点上,先经 otp_clock_from_code 折回真实验证码窗口的中点再
 * 写入(60 秒账户返回窗口起点+30,30 秒账户不变),否则 60 秒账户的时钟最多
 * 落后近一分钟。已有时基时只搜 ±2 分钟窗口(覆盖输入耗时);从未校准(新机或
 * 断过电池)则从锚点时间起全量搜索——锚点=上次校准时间(NVS 持久)或固件构建
 * 时间,上界放宽到数年以覆盖搁置后才重新校准的设备。全量搜索在按键任务里
 * 同步执行,期间持有 LVGL 锁,进度用 lv_refr_now 直接刷新。 */
static bool finish_clock(void) {
    if (s_app.store.count == 0) {
        open_error_to("请先新增账号", OTP_SCREEN_MENU);
        return false;
    }
    const otp_account_t *account =
        &s_app.store.accounts[s_app.selected < s_app.store.count ? s_app.selected : 0u];

    if (s_app.store.clock_ready) {
        uint64_t base = otp_store_now(&s_app.store);
        uint64_t anchor = base - (base % OTP_PERIOD_SEC);
        for (int delta = -4; delta <= 4; ++delta) {
            uint64_t candidate = anchor + (uint64_t)((int64_t)delta * (int64_t)OTP_PERIOD_SEC);
            if (clock_candidate_matches(account, candidate)) {
                return accept_clock(otp_clock_from_code(candidate, account->period));
            }
        }
        open_error("校验失败");
        return false;
    }

    const uint64_t from = s_app.store.last_unix > 0u ? s_app.store.last_unix - 600u
                                                     : (uint64_t)OTP_BUILD_UNIX;
    const uint64_t span = s_app.store.last_unix > 0u ? 3ull * 365ull * 86400ull
                                                     : 365ull * 86400ull;
    const uint64_t steps = span / OTP_PERIOD_SEC;
    for (uint64_t step = 0u; step < steps; ++step) {
        if ((step & 0x3fffu) == 0u) search_progress(step, steps);
        uint64_t candidate = from + step * OTP_PERIOD_SEC;
        if (clock_candidate_matches(account, candidate)) {
            return accept_clock(otp_clock_from_code(candidate, account->period));
        }
    }
    open_error("校验失败");
    return false;
}

/* 重建存储:交 otp_store_rebuild 完成(两级:先只清本应用命名空间并写空库;
 * 失败才整分区擦除重来——会连同蓝牙配对一起清掉)。成功=内存库清零、按可用
 * 处理、回空列表;失败=报错并保持存储不可用。 */
static void rebuild_confirm(void) {
    if (otp_store_rebuild(&s_app.store) != ESP_OK) {
        open_error_to("重建失败", OTP_SCREEN_LIST);
        return;
    }
    s_app.storage_ok = true;
    s_app.selected = 0;
    s_app.list_first = 0;
    s_code_cache.account = NULL;
    s_app.screen = OTP_SCREEN_LIST;
}

static void sleep_warn(const char *step, esp_err_t err) {
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "deep sleep 继续:%s 失败: %s", step, esp_err_to_name(err));
    }
}

/* 按 demo_low_power.c 的 BSP 契约入睡:先拒绝"按住入睡",定时唤醒源在按键
 * 交回(终结性)之前武装并检查;本函数运行于 LVGL 定时器回调,display 停止
 * 天然与 LVGL 刷屏互斥,无需再取 bsp_lvgl_lock。 */
static void enter_sleep(void) {
    int mv = bsp_button_read_mv();
    if (mv >= 0 && mv < BSP_BTN_MV_RELEASED_MIN) return;   /* 按住:等下一轮 tick */
    int level = 0;
    if (bsp_button_prepare_deep_sleep(&level) != ESP_OK) esp_restart();
    sleep_warn("GPIO wake arm",
               esp_deep_sleep_enable_gpio_wakeup(1ULL << BSP_BTN_GPIO,
                                                 ESP_GPIO_WAKEUP_GPIO_LOW));
    sleep_warn("CW2017 suspend", bsp_battery_sleep());
    sleep_warn("ES8311 suspend", bsp_audio_sleep());
    sleep_warn("I2S pin release", bsp_audio_prepare_deep_sleep());
    sleep_warn("shared I2C pin release", bsp_i2c_prepare_deep_sleep());
    sleep_warn("ST7789 suspend", bsp_display_prepare_deep_sleep());
    esp_deep_sleep_start();
    esp_restart();
}

static bool link_write(const char *text) {
    /* 纯蓝牙场景没有主机取走 USB 数据,256 字节发送缓冲永远腾不出来,每行会
     * 白等满 100 毫秒超时;未连接时直接跳过 USB 写。连接时维持原 100 毫秒
     * 超时;USB 路径不回报错误。B2:两个通道各自发送,结果再相或——不能写成
     * `usb_written || otp_ble_reply(text)`,短路会让插着电脑(哪怕只取电)时
     * 蓝牙一路收不到任何应答,是「USB+手机」场景的回归。otp_ble_reply 在
     * 未就绪时自身就是 no-op,无条件调用没有代价。返回值表示「至少有一个
     * 通道接受了这一行」,两个都不通才返回 false 停止多行 LIST/EXPORT 的
     * 剩余行;只连 USB 时视为已发送,不会因蓝牙未就绪卡在第一行。 */
    bool usb_written = false;
    if (usb_serial_jtag_is_connected()) {
        (void)usb_serial_jtag_write_bytes((const uint8_t *)text, strlen(text),
                                          pdMS_TO_TICKS(100));
        usb_written = true;
    }
    bool ble_sent = otp_ble_reply(text);
    return usb_written || ble_sent;
}

/* 应用一条已解析的联机指令:只在 LVGL 锁内改库/更新界面,并把应答(含 LIST/
 * EXPORT 的账户库快照)写进静态发送区;真正的发送由 link_handle_line 在放锁
 * 之后完成,锁外不再访问 s_app。之前每一行都在锁内 link_write,32 账户的
 * LIST/EXPORT 有 33 行,USB/蓝牙阻塞期间按键任务拿不到界面锁,事件被丢弃。 */
static void link_apply(otp_link_msg_t *msg) {
    s_link_code_idx = -1;
    s_link_pending = OTP_LINK_CMD_NONE;
    switch (msg->cmd) {
    case OTP_LINK_CMD_ADD: {
        /* 存储不可用时拒绝一切会写库的操作:内存里的账户库也不动,
         * 否则一次保存就会用空库覆盖 NVS 里的旧数据。 */
        if (!s_app.storage_ok) {
            strcpy(s_link_reply, "ERR 存储不可用\n");
            break;
        }
        otp_status_t st = OTP_OK;
        store_write_t wr = store_write(stage_add_account, &msg->account, &st);
        if (wr == STORE_WRITE_EDIT) {
            snprintf(s_link_reply, sizeof(s_link_reply), "ERR %s\n",
                     st == OTP_ERR_FULL ? "已满" : "名称重复");
        } else if (wr == STORE_WRITE_SAVE) {
            strcpy(s_link_reply, "ERR 保存失败\n");
        } else {
            s_app.selected = (uint8_t)(s_app.store.count - 1u);
            s_link_code_idx = s_app.store.clock_ready ? (int8_t)(s_app.store.count - 1u) : -1;
            snprintf(s_link_reply, sizeof(s_link_reply), "OK ADD %s\n", msg->account.name);
            snprintf(s_link_last, sizeof(s_link_last), "新增 %s", msg->account.name);
        }
        break;
    }
    case OTP_LINK_CMD_TIME:
        if (!s_app.storage_ok) {
            strcpy(s_link_reply, "ERR 存储不可用\n");
            break;
        }
        if (!commit_clock(msg->unix_sec)) {
            strcpy(s_link_reply, "ERR 保存失败\n");
        } else {
            strcpy(s_link_reply, "OK TIME\n");
            snprintf(s_link_last, sizeof(s_link_last), "时间已同步");
        }
        break;
    case OTP_LINK_CMD_TIME_GET:
        snprintf(s_link_reply, sizeof(s_link_reply), "TIME %llu\nOK TIME\n",
                 (unsigned long long)otp_store_now(&s_app.store));
        break;
    case OTP_LINK_CMD_DEL: {
        if (!s_app.storage_ok) {
            strcpy(s_link_reply, "ERR 存储不可用\n");
            break;
        }
        /* 记住被删账户在旧库中的下标(L3):删除后其后的账户前移一位,
         * selected 落在被删账户之后时要跟着减一,继续选中同一个账户。 */
        int removed_idx = -1;
        for (uint8_t i = 0u; i < s_app.store.count; ++i) {
            if (strcmp(s_app.store.accounts[i].name, msg->account.name) == 0) {
                removed_idx = i;
                break;
            }
        }
        store_write_t wr = store_write(stage_remove_name, msg->account.name, NULL);
        if (wr == STORE_WRITE_EDIT) {
            strcpy(s_link_reply, "ERR 无此账号\n");
        } else if (wr == STORE_WRITE_SAVE) {
            strcpy(s_link_reply, "ERR 保存失败\n");
        } else {
            if (removed_idx >= 0 && (uint8_t)removed_idx < s_app.selected &&
                s_app.selected > 0u) {
                s_app.selected--;
            }
            if (s_app.selected >= s_app.store.count && s_app.store.count) {
                s_app.selected = (uint8_t)(s_app.store.count - 1u);
            }
            strcpy(s_link_reply, "OK DEL\n");
            snprintf(s_link_last, sizeof(s_link_last), "删除 %s", msg->account.name);
        }
        break;
    }
    case OTP_LINK_CMD_LIST:
        /* 每账号一行与 EXPORT 同构,逐行发回:32 账号的一行式应答会被应答
         * 缓冲和 BLE MTU 截断。存储不可用时不回 OK(否则主机会把已有备份
         * 清空);锁内只做快照,行的发送在放锁后进行。 */
        if (!s_app.storage_ok) {
            strcpy(s_link_reply, "ERR 存储不可用\n");
            break;
        }
        s_link_snapshot = s_app.store;
        s_link_pending = OTP_LINK_CMD_LIST;
        snprintf(s_link_reply, sizeof(s_link_reply), "OK LIST %u\n",
                 (unsigned)s_app.store.count);
        snprintf(s_link_last, sizeof(s_link_last), "列出 %u 个", (unsigned)s_app.store.count);
        break;
    case OTP_LINK_CMD_EXPORT:
        /* 行在 otp_link.c 的纯函数里格式化:名称百分号编码,方便主机测试做
         * 格式化/解析回环。密钥是 EXPORT 独有的例外;同样锁内快照、锁外逐行
         * 发送,发完清零快照。 */
        if (!s_app.storage_ok) {
            strcpy(s_link_reply, "ERR 存储不可用\n");
            break;
        }
        s_link_snapshot = s_app.store;
        s_link_pending = OTP_LINK_CMD_EXPORT;
        snprintf(s_link_reply, sizeof(s_link_reply), "OK EXPORT %u\n",
                 (unsigned)s_app.store.count);
        snprintf(s_link_last, sizeof(s_link_last), "导出 %u 个", (unsigned)s_app.store.count);
        break;
    default:
        strcpy(s_link_reply, "ERR 未知指令\n");
        break;
    }
    s_link_count++;
    s_code_cache.account = NULL; /* 指令可能改库/改时钟:作废当前码缓存 */
    if (s_app.screen == OTP_SCREEN_LIST || s_app.screen == OTP_SCREEN_CODE ||
        s_app.screen == OTP_SCREEN_LINK) {
        render();
    }
}

static void link_handle_line(const char *line) {
    otp_power_activity(&s_power);
    otp_link_msg_t msg;
    const char *err = NULL;
    if (!otp_link_parse(line, &msg, &err)) {
        char bad[80];
        snprintf(bad, sizeof(bad), "ERR %s\n", err);
        link_write(bad);
        return;
    }
    if (!bsp_lvgl_lock(1000)) {
        link_write("ERR 忙\n");
        return;
    }
    link_apply(&msg);
    bsp_lvgl_unlock();

    /* 锁外发送:从这里开始不再访问 s_app,只碰静态发送区。LIST/EXPORT 先逐行
     * 发(某行发送返回 false 即停,剩余行不发,避免每行白等重试),结束行总是
     * 发出,让主机靠行数不符发现传输中断。 */
    if (s_link_pending == OTP_LINK_CMD_LIST || s_link_pending == OTP_LINK_CMD_EXPORT) {
        char line_out[OTP_LINK_LINE_MAX];
        unsigned count = s_link_snapshot.count;
        for (unsigned i = 0u; i < count; ++i) {
            bool sent;
            if (s_link_pending == OTP_LINK_CMD_LIST) {
                snprintf(line_out, sizeof(line_out), "LIST %u %s\n",
                         i + 1u, s_link_snapshot.accounts[i].name);
                sent = link_write(line_out);
            } else {
                sent = otp_link_format_export(&s_link_snapshot.accounts[i],
                                              line_out, sizeof(line_out)) &&
                       link_write(line_out);
            }
            if (!sent) break;
        }
        memset(&s_link_snapshot, 0, sizeof(s_link_snapshot)); /* 密钥不残留 */
        s_link_pending = OTP_LINK_CMD_NONE;
    }
    link_write(s_link_reply);
}

static void link_task(void *arg) {
    (void)arg;
    char line[OTP_LINK_LINE_MAX];
    size_t fill = 0;
    link_write("OK LINK OPEN\n");
    otp_ble_start();
    while (s_link_open) {
        uint8_t ch = 0;
        int n = usb_serial_jtag_read_bytes(&ch, 1, pdMS_TO_TICKS(100));
        if (n > 0) {
            if (ch == '\n' || ch == '\r') {
                if (fill > 0) {
                    line[fill] = '\0';
                    fill = 0;
                    link_handle_line(line);
                }
            } else if (fill + 1u >= sizeof(line)) {
                fill = 0;
                link_write("ERR 行太长\n");
            } else {
                line[fill++] = (char)ch;
            }
        }
        while (otp_ble_pop_line(s_ble_line, sizeof(s_ble_line))) {
            link_handle_line(s_ble_line);
        }
    }
    link_write("OK LINK CLOSE\n");
    /* 蓝牙还连着时给这条横幅留出送达时间:通知只是排进了发送队列,紧接着拆链
     * 对端就收不到它(2026-12-31 真机:Windows 上只见断开、不见横幅)。数据线
     * 不经过协议栈,不需要等。 */
    if (otp_ble_ready()) vTaskDelay(pdMS_TO_TICKS(200));
    otp_ble_stop();
    ESP_LOGI(TAG, "stack hwm bytes: link=%u keys=%u",
             (unsigned)(uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)),
             s_key_task ? (unsigned)(uxTaskGetStackHighWaterMark(s_key_task) *
                                     sizeof(StackType_t)) : 0u);
    s_link_task = NULL;
    vTaskDelete(NULL);
}

static bool link_start(void) {
    /* M2:旧联机任务还没退出(句柄只在任务自身退出时清空)时不允许重开,
     * 否则两个任务共用 s_link_reply / s_link_snapshot / s_link_pending,旧
     * 任务退出时的 otp_ble_stop() 还会关掉新会话。创建失败同样返回 false,
     * 由调用点决定去留,这里不再自行切错误页。 */
    if (s_link_task != NULL) return false;
    s_link_last[0] = '\0';
    s_link_count = 0;
    s_link_open = true;
    if (xTaskCreate(link_task, "otp_link", 4096, NULL, 4, &s_link_task) != pdPASS) {
        s_link_open = false;
        s_link_task = NULL;
        return false;
    }
    return true;
}

static void link_stop(void) {
    s_link_open = false;   /* 任务在下个 100ms 轮询自行退出 */
}

static void tick(lv_timer_t *timer) {
    (void)timer;
    /* 联机页=正被电脑/手机操作：配对与手动输密钥都可能超过 60s 空闲阈值，
     * 页面开着就不睡（退出页面即恢复常规策略；BLE/USB 也只在该页开放）。 */
    if (s_app.screen == OTP_SCREEN_LINK) otp_power_activity(&s_power);
    otp_power_advance(&s_power, 250u);
    bsp_display_backlight(otp_power_backlight(&s_power));
    if (++s_soc_tick >= 20u) {   /* 每 5 秒刷新一次电量读数(走 I2C,不能每 tick 读) */
        s_soc_tick = 0u;
        battery_refresh();
    }
    if (s_app.screen == OTP_SCREEN_LIST || s_app.screen == OTP_SCREEN_CODE ||
        s_app.screen == OTP_SCREEN_VERIFY || s_app.screen == OTP_SCREEN_LINK ||
        s_app.screen == OTP_SCREEN_ADJUST) render();
    if (otp_power_should_sleep(&s_power)) enter_sleep();
}

static void handle_navigation(int button, int event, uint8_t *index, uint8_t count) {
    if (event != BSP_BTN_CLICK || count == 0) return;
    if (button == BSP_BTN_UP) *index = (*index + count - 1u) % count;
    if (button == BSP_BTN_DOWN) *index = (*index + 1u) % count;
}

static void handle_key(int button, int event) {
    otp_power_activity(&s_power);
    bsp_display_backlight(OTP_BACKLIGHT_ACTIVE);
    if (event == BSP_BTN_LONG && button == BSP_BTN_OK) {
        if (s_app.screen == OTP_SCREEN_SECRET) finish_account();
        else if (s_app.screen == OTP_SCREEN_CLOCK) finish_clock();
        else if (s_app.screen == OTP_SCREEN_VERIFY) {
            /* S2:取消核对,清掉待核对账号的同时作废码缓存。 */
            memset(&s_verify, 0, sizeof(s_verify));
            s_code_cache.account = NULL;
            clear_draft();
            s_app.screen = OTP_SCREEN_LIST;
        }
        else if (s_app.screen == OTP_SCREEN_ERROR) s_app.screen = s_app.return_screen;
        else if (s_app.screen == OTP_SCREEN_ADJUST) s_app.screen = OTP_SCREEN_MENU;
        else if (s_app.screen == OTP_SCREEN_REBUILD) s_app.screen = OTP_SCREEN_LIST;
        else if (s_app.screen == OTP_SCREEN_LIST) s_app.screen = OTP_SCREEN_MENU;
        else {
            /* 码表/菜单/联机等：长按 OK 回列表；离开码表页顺带解除遮码，
             * 离开联机页先停联机（BLE/USB 只在联机页开放）。 */
            if (s_app.screen == OTP_SCREEN_LINK) link_stop();
            s_app.code_masked = false;
            s_app.screen = OTP_SCREEN_LIST;
        }
        render();
        return;
    }
    if (event == BSP_BTN_LONG && button == BSP_BTN_DOWN &&
        (s_app.screen == OTP_SCREEN_LIST || s_app.screen == OTP_SCREEN_CODE)) {
        /* 长按下键：码表/账户页直通电脑联机，免菜单翻找。M2:旧联机任务还没
         * 退出或创建失败时不切页，留在当前页报「联机忙」。 */
        s_app.code_masked = false;
        if (link_start()) {
            s_app.screen = OTP_SCREEN_LINK;
        } else {
            open_error_to("联机忙", s_app.screen);
        }
        render();
        return;
    }
    if (event == BSP_BTN_LONG && button == BSP_BTN_UP &&
        (s_app.screen == OTP_SCREEN_NAME || s_app.screen == OTP_SCREEN_SECRET ||
         s_app.screen == OTP_SCREEN_CLOCK)) {
        /* 长按上键=取消录入/校时:清空草稿回菜单页。存储不可用等场景下不再
         * 被卡死在「录完只能进错误页」的流程里;其它页面长按上键维持无动作。 */
        clear_draft();
        s_app.screen = OTP_SCREEN_MENU;
        render();
        return;
    }
    if (event != BSP_BTN_CLICK) return;

    switch (s_app.screen) {
    case OTP_SCREEN_LIST:
        /* 只有上/下点击移动选择；OK 点击保持 selected 不动，直接进当前项。 */
        if (s_app.store.count && (button == BSP_BTN_UP || button == BSP_BTN_DOWN)) {
            s_app.selected = (uint8_t)otp_view_move(s_app.selected, s_app.store.count,
                                                    button == BSP_BTN_UP ? -1 : +1);
        }
        if (button == BSP_BTN_OK) {
            if (s_app.store.count) {
                s_app.code_masked = false;
                s_app.screen = OTP_SCREEN_CODE;
            } else if (s_app.storage_ok) {
                s_app.screen = OTP_SCREEN_MENU;
            } else {
                s_app.screen = OTP_SCREEN_REBUILD;
            }
        }
        break;
    case OTP_SCREEN_CODE:
        /* 上下键切换账户(环绕)并解除遮码;OK 键在遮码/显示之间切换。 */
        if (s_app.store.count && (button == BSP_BTN_UP || button == BSP_BTN_DOWN)) {
            s_app.selected = (uint8_t)otp_view_move(s_app.selected, s_app.store.count,
                                                    button == BSP_BTN_UP ? -1 : +1);
            s_app.code_masked = false;
            s_code_cache.account = NULL;
        } else if (button == BSP_BTN_OK) {
            s_app.code_masked = !s_app.code_masked;
        }
        break;
    case OTP_SCREEN_REBUILD:
        if (button == BSP_BTN_OK) rebuild_confirm();
        break;
    case OTP_SCREEN_MENU:
        handle_navigation(button, event, &s_app.menu_item, OTP_MENU_COUNT);
        if (button == BSP_BTN_OK) {
            if (s_app.menu_item == OTP_MENU_ADD) {
                /* 存储不可用时录入是死胡同(输完必然保存失败),入口拦下。 */
                if (!s_app.storage_ok) {
                    open_error_to("存储不可用", OTP_SCREEN_MENU);
                } else if (s_app.store.count >= OTP_STORE_MAX) {
                    /* S3:库满同样别让用户输完才发现(与联机 ADD 同一上限)。 */
                    open_error_to("已满", OTP_SCREEN_MENU);
                } else {
                    clear_draft();
                    s_app.screen = OTP_SCREEN_NAME;
                }
            } else if (s_app.menu_item == OTP_MENU_CLOCK) {
                /* S7:先拦存储不可用(校时要落盘),再拦空库(校时靠参照账户
                 * 出码),都不给输完再报错。 */
                if (!s_app.storage_ok) {
                    open_error_to("存储不可用", OTP_SCREEN_MENU);
                } else if (s_app.store.count == 0) {
                    open_error_to("请先新增账号", OTP_SCREEN_MENU);
                } else {
                    clear_draft();
                    s_app.screen = OTP_SCREEN_CLOCK;
                }
            } else if (s_app.menu_item == OTP_MENU_ADJUST) {
                s_app.adjust_offset = 0;
                s_app.screen = OTP_SCREEN_ADJUST;
            } else if (s_app.menu_item == OTP_MENU_LINK) {
                /* M2:联机忙/创建失败时不切页，回菜单页报错。 */
                if (link_start()) {
                    s_app.screen = OTP_SCREEN_LINK;
                } else {
                    open_error_to("联机忙", OTP_SCREEN_MENU);
                }
            } else {
                s_app.screen = OTP_SCREEN_CONFIRM;
            }
        }
        break;
    case OTP_SCREEN_NAME:
    case OTP_SCREEN_SECRET: {
        bool secret = s_app.screen == OTP_SCREEN_SECRET;
        const char *alphabet = secret ? SECRET_CHARS : NAME_CHARS;
        uint8_t alphabet_len = (uint8_t)strlen(alphabet);
        handle_navigation(button, event, &s_app.cursor, alphabet_len);
        if (button == BSP_BTN_OK) {
            char *target = secret ? s_app.secret : s_app.name;
            uint8_t *len = secret ? &s_app.secret_len : &s_app.name_len;
            uint8_t limit = secret ? 52u : OTP_NAME_MAX;
            char chosen = alphabet[s_app.cursor];
            /* '>' 只结束名称，不写进账号名。名称页先截断再切到密钥页。 */
            if (!secret && chosen == '>') {
                if (*len == 0) open_error("名称不能空");
                else {
                    s_app.cursor = 0;
                    s_app.screen = OTP_SCREEN_SECRET;
                }
                break;
            }
            if (*len < limit) {
                target[(*len)++] = chosen;
                target[*len] = '\0';
            }
            if (!secret && *len == OTP_NAME_MAX) {
                s_app.cursor = 0;
                s_app.screen = OTP_SCREEN_SECRET;
            }
        }
        break;
    }
    case OTP_SCREEN_CLOCK:
        if (button == BSP_BTN_UP || button == BSP_BTN_DOWN) {
            char *digit = &s_app.pending_code[s_app.cursor];
            *digit = button == BSP_BTN_UP ? (*digit == '9' ? '0' : (char)(*digit + 1))
                                          : (*digit == '0' ? '9' : (char)(*digit - 1));
        } else if (button == BSP_BTN_OK) {
            s_app.cursor = (uint8_t)((s_app.cursor + 1u) % s_app.pending_digits);
        }
        break;
    case OTP_SCREEN_CONFIRM:
        if (button == BSP_BTN_OK && s_app.store.count) {
            /* 存储不可用时确认键不动库不保存,只给错误页提示。 */
            if (!s_app.storage_ok) {
                open_error_to("存储不可用", OTP_SCREEN_MENU);
            } else {
                uint8_t idx = s_app.selected;
                if (store_write(stage_remove_index, &idx, NULL) != STORE_WRITE_OK) {
                    /* 保存失败:内存库未变,留在确认页可重试。 */
                    open_error_to("保存失败", OTP_SCREEN_CONFIRM);
                } else {
                    if (s_app.selected >= s_app.store.count && s_app.store.count) {
                        s_app.selected = (uint8_t)(s_app.store.count - 1u);
                    }
                    s_app.screen = OTP_SCREEN_LIST;
                }
            }
        }
        break;
    case OTP_SCREEN_ADJUST:
        if (!s_app.store.clock_ready) break;
        if (button == BSP_BTN_UP && s_app.adjust_offset < 59) s_app.adjust_offset++;
        else if (button == BSP_BTN_DOWN && s_app.adjust_offset > -59) s_app.adjust_offset--;
        else if (button == BSP_BTN_OK) {
            /* 存储不可用时不写时不保存,账户库保持原样。 */
            if (!s_app.storage_ok) {
                open_error_to("存储不可用", OTP_SCREEN_MENU);
            } else {
                uint64_t now = otp_store_now(&s_app.store);
                uint64_t target = (uint64_t)((int64_t)now + s_app.adjust_offset);
                if (!commit_clock(target)) {
                    open_error_to("保存失败", OTP_SCREEN_MENU);
                } else {
                    set_status("时间已微调");
                    s_app.screen = OTP_SCREEN_MENU;
                }
            }
        }
        break;
    case OTP_SCREEN_VERIFY:
        if (button == BSP_BTN_OK) (void)commit_verify();
        break;
    case OTP_SCREEN_LINK:
        link_stop();
        s_app.screen = OTP_SCREEN_LIST;
        break;
    case OTP_SCREEN_ERROR:
        s_app.screen = s_app.return_screen;
        break;
    default:
        break;
    }
    render();
}

static void key_task(void *arg) {
    (void)arg;
    otp_key_t key;
    while (xQueueReceive(s_keys, &key, portMAX_DELAY) == pdTRUE) {
        if (!bsp_lvgl_lock(300)) continue;
        handle_key(key.button, key.event);
        bsp_lvgl_unlock();
    }
}

static void button_callback(bsp_btn_t button, bsp_btn_ev_t event, void *user) {
    (void)user;
    /* main.c consumes the wake guard before any application action. */
    extern void on_key(int button, int event);
    on_key((int)button, (int)event);
}

void otp_button_event(int button, int event) {
    /* Queue every event. main.c owns the wake guard and may still need a
     * release that arrives before its input-ready flag is set. */
    otp_key_t key = {.button = (int)button, .event = (int)event};
    if (s_keys) (void)xQueueSend(s_keys, &key, 0);
}

esp_err_t otp_app_start(void) {
    memset(&s_app, 0, sizeof(s_app));
    memset(&s_verify, 0, sizeof(s_verify));
    /* 屏上时间显示用东八区墙钟（微调页 HH:MM:SS 与手机对表）。 */
    setenv("TZ", "CST-8", 1);
    tzset();
    s_link_code_idx = -1;
    otp_power_reset(&s_power);
    clear_draft();
    esp_err_t err = otp_store_load(&s_app.store);
    s_app.storage_ok = err == ESP_OK;
    if (err != ESP_OK) set_status("存储不可用");
    s_app.screen = OTP_SCREEN_LIST;

    if (bsp_display_init() != ESP_OK || !bsp_lvgl_init()) return ESP_FAIL;
    bsp_display_backlight(OTP_BACKLIGHT_ACTIVE);
    s_app.battery_ok = bsp_battery_init() == ESP_OK;
    battery_refresh();
    (void)bsp_audio_init();
    (void)bsp_audio_sleep();

    usb_serial_jtag_driver_config_t link_cfg = {
        .rx_buffer_size = 256,
        .tx_buffer_size = 256,
    };
    (void)usb_serial_jtag_driver_install(&link_cfg);

    s_keys = xQueueCreate(8, sizeof(otp_key_t));
    if (!s_keys || xTaskCreate(key_task, "otp_keys", 4096, NULL, 5, &s_key_task) != pdPASS) return ESP_ERR_NO_MEM;
    s_app.buttons_ok = bsp_button_init(button_callback, NULL) == ESP_OK;
    if (!bsp_lvgl_lock(1000)) return ESP_ERR_TIMEOUT;
    build_screen();
    s_timer = lv_timer_create(tick, 250, NULL);
    bsp_lvgl_unlock();
    s_ready = true;
    ESP_LOGI(TAG, "离线验证码就绪 accounts=%u clock=%d", s_app.store.count, s_app.store.clock_ready);
    return ESP_OK;
}

void otp_app_stop(void) {
    s_ready = false;
    if (s_key_task) {
        vTaskDelete(s_key_task);
        s_key_task = NULL;
    }
    if (s_keys) {
        vQueueDelete(s_keys);
        s_keys = NULL;
    }
}

uint64_t otp_app_now(const otp_app_t *app) {
    return app ? otp_store_now(&app->store) : 0u;
}

const char *otp_app_status(const otp_app_t *app) {
    return app ? app->status : "";
}
