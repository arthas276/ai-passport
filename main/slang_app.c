#include "slang_app.h"

#include "slang_core.h"
#include "slang_nav.h"
#include "slang_power.h"
#include "slang_ui_text.h"
#include "slang_view.h"
#include "bsp_audio.h"
#include "bsp_battery.h"
#include "bsp_button.h"
#include "bsp_display.h"
#include "bsp_i2c.h"
#include "bsp_pins.h"

#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "lvgl.h"

#include <stdio.h>
#include <string.h>

LV_FONT_DECLARE(slang_font_16);
LV_FONT_DECLARE(slang_font_20);

/* 家族夜航蓝（与 EAR BUDDY / BREATHE / TUNER / IT黄历 同一组色值）；
 * 金色是本应用的身份色，只用在顶栏、选择页大字和分类标签上。 */
#define C_BG     0x1B263B
#define C_CARD   0x24344D
#define C_TRACK  0x3A4C6E
#define C_INK    0xEDEFF3
#define C_DIM    0x8D99AE
#define C_ACCENT 0xFFD166

#define TICK_MS 250u
#define SOC_PERIOD_TICKS 20u   /* CW2017 走 I2C，电量每 5 秒读一次 */
#define HINT_PERIOD_TICKS 10u  /* 词条卡底栏每 2.5 秒换下一句长按提示 */

static const char *TAG = "slang";

typedef struct {
    int button;
    int event;
} slang_key_t;

static const char *const LIST_HINTS[] = {
    SLANG_T_HINT_LETTER,
    SLANG_T_HINT_CATEGORY,
    SLANG_T_HINT_JUMP,
};
#define LIST_HINT_COUNT ((uint8_t)(sizeof(LIST_HINTS) / sizeof(LIST_HINTS[0])))

static slang_nav_t s_nav;
static bool s_battery_ok;
static slang_power_t s_power;

static lv_obj_t *s_root;
static lv_obj_t *s_top_l;    /* 顶栏左：应用名或当前筛选 */
static lv_obj_t *s_top_r;    /* 顶栏右：电量 */
static lv_obj_t *s_card;
static lv_obj_t *s_title;    /* 卡内词条 20px */
static lv_obj_t *s_meta;     /* 卡内「读法 · 拼音」 */
static lv_obj_t *s_well;     /* 卡内释义井 */
static lv_obj_t *s_gloss;    /* 井内释义 */
static lv_obj_t *s_chip;     /* 卡内分类标签底 */
static lv_obj_t *s_chip_text;
static lv_obj_t *s_short;    /* 标签右侧短评 */
static lv_obj_t *s_big;      /* 选择页大字 */
static lv_obj_t *s_sub;      /* 选择页说明 */
static lv_obj_t *s_samples;  /* 选择页样例词条 */
static lv_obj_t *s_hint1;    /* 底栏上行：翻页提示 */
static lv_obj_t *s_hint2;    /* 底栏下行：长按提示 */
static lv_timer_t *s_timer;
static QueueHandle_t s_keys;

/* render() 跑在 4KB 的按键任务栈上：折行后的释义和样例串放静态区。 */
static char s_gloss_buf[80];
static char s_samples_buf[128];
static char s_meta_buf[48];
static uint8_t s_hint_step;  /* 词条卡底栏轮到第几句 */
static uint8_t s_hint_tick;

static int s_soc = -1;      /* 缓存电量读数:CW2017 走 I2C,不能每 250ms 读一次 */
static uint8_t s_soc_tick;

static void battery_refresh(void) {
    if (s_battery_ok) s_soc = bsp_battery_soc();
}

static void refresh_battery_text(void) {
    char battery[12];
    if (!s_battery_ok || s_soc < 0) snprintf(battery, sizeof battery, "--");
    else snprintf(battery, sizeof battery, "%d%%", s_soc);
    lv_label_set_text(s_top_r, battery);
}

static void ui_show(lv_obj_t *obj, bool show_it) {
    if (show_it) lv_obj_clear_flag(obj, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(obj, LV_OBJ_FLAG_HIDDEN);
}

static lv_obj_t *add_label(lv_obj_t *parent, int32_t w, const lv_font_t *font, uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_width(label, w);
    lv_obj_set_style_text_font(label, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(label, lv_color_hex(color), LV_PART_MAIN);
    lv_label_set_long_mode(label, LV_LABEL_LONG_WRAP);
    return label;
}

/* 无内边距、不可滚动的圆角色块。fill 为 0 表示透明；border 为负数表示不描边。 */
static lv_obj_t *add_panel(lv_obj_t *parent, int32_t x, int32_t y, int32_t w, int32_t h,
                           int32_t radius, uint32_t fill, int32_t border) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_align(obj, LV_ALIGN_TOP_LEFT, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(obj, lv_color_hex(fill), 0);
    lv_obj_set_style_bg_opa(obj, fill ? LV_OPA_COVER : LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(obj, border < 0 ? 0 : 1, 0);
    if (border >= 0) lv_obj_set_style_border_color(obj, lv_color_hex((uint32_t)border), 0);
    lv_obj_set_style_border_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_shadow_width(obj, 0, 0);
    return obj;
}

/* 卡内只给词条卡用的控件显隐；选择页的大字、说明、样例反向。
 * 短评只属于词条卡：这里一律收起，免得跟着留在选择页上，由 show_list 按当前词条决定。 */
static void show_card_list(bool list) {
    ui_show(s_title, list);
    ui_show(s_meta, list);
    ui_show(s_well, list);
    ui_show(s_chip, list);
    ui_show(s_short, false);
    ui_show(s_big, !list);
    ui_show(s_sub, !list);
    ui_show(s_samples, !list);
}

static void show_list(void) {
    const slang_entry_t *entry = slang_nav_entry(&s_nav);
    if (!entry) return;

    if (s_nav.filter == SLANG_FILTER_LETTER) {
        lv_label_set_text_fmt(s_top_l, "%c" SLANG_T_SEPARATOR "%u/%u",
                              (int)(s_nav.letter - 'a' + 'A'), (unsigned)(s_nav.selected + 1u), (unsigned)s_nav.match_count);
    } else if (s_nav.filter == SLANG_FILTER_CATEGORY) {
        lv_label_set_text_fmt(s_top_l, "%s" SLANG_T_SEPARATOR "%u/%u",
                              slang_cat_name(s_nav.cat), (unsigned)(s_nav.selected + 1u), (unsigned)s_nav.match_count);
    } else {
        lv_label_set_text_fmt(s_top_l, "%s" SLANG_T_SEPARATOR "%u/%u",
                              SLANG_T_APP, (unsigned)(s_nav.selected + 1u), (unsigned)s_nav.match_count);
    }

    lv_label_set_text(s_title, entry->title);
    lv_label_set_text(s_meta, slang_meta_text(entry, s_meta_buf, sizeof s_meta_buf));

    /* 单行与两行都在井内垂直居中：(68-20)/2 与 (68-2*20)/2 */
    const uint8_t breaks = slang_view_wrap(entry->gloss, SLANG_GLOSS_W, s_gloss_buf, sizeof s_gloss_buf);
    lv_label_set_text(s_gloss, s_gloss_buf);
    lv_obj_set_y(s_gloss, breaks ? SLANG_GLOSS_Y_TWO : SLANG_GLOSS_Y_ONE);

    const char *name = slang_cat_name(entry->cat);
    const int32_t chip_w = SLANG_CHIP_PAD * 2 + (int32_t)slang_view_text_w(name, SLANG_EM_16);
    lv_label_set_text(s_chip_text, name);
    lv_obj_set_width(s_chip, chip_w);
    if (slang_short_adds(entry)) {
        const int32_t x = SLANG_PAD_X + chip_w + SLANG_ROW_GAP;
        lv_label_set_text(s_short, entry->short_gloss);
        lv_obj_set_x(s_short, x);
        lv_obj_set_width(s_short, SLANG_PAD_X + SLANG_ROW_W - x);
    }

    show_card_list(true);
    ui_show(s_short, slang_short_adds(entry));
    lv_label_set_text(s_hint1, SLANG_T_HINT_BROWSE);
    lv_label_set_text(s_hint2, LIST_HINTS[s_hint_step]);
}

/* 选择页：letters 为真是首字母页，否则是分类页。 */
static void show_picker(bool letters) {
    if (letters) {
        const char key = (char)s_nav.letter;
        const char shown[2] = {(char)(key - 'a' + 'A'), '\0'};
        lv_label_set_text_fmt(s_top_l, "%c" SLANG_T_SEPARATOR "%u" SLANG_T_UNIT,
                              (int)shown[0], (unsigned)slang_nav_letter_count(key));
        lv_label_set_text(s_big, shown);
        lv_label_set_text(s_sub, SLANG_T_LETTER_SUB);
        slang_nav_samples(key, 0u, true, s_samples_buf, sizeof s_samples_buf);
        lv_label_set_text(s_hint1, SLANG_T_PICK_LETTER);
    } else {
        const slang_cat_info_t *info = slang_cat_at(s_nav.cat);
        if (!info) return;
        lv_label_set_text_fmt(s_top_l, "%s" SLANG_T_SEPARATOR "%u" SLANG_T_UNIT,
                              info->name, (unsigned)slang_cat_size(s_nav.cat));
        lv_label_set_text(s_big, info->name);
        lv_label_set_text(s_sub, info->hint);
        slang_nav_samples(0, s_nav.cat, false, s_samples_buf, sizeof s_samples_buf);
        lv_label_set_text(s_hint1, SLANG_T_PICK_CATEGORY);
    }
    lv_label_set_text(s_samples, s_samples_buf);
    lv_label_set_text(s_hint2, SLANG_T_PICK_BACK);
    show_card_list(false);
}

static void render(void) {
    if (!s_root) return;
    if (s_nav.view == SLANG_VIEW_LIST) show_list();
    else show_picker(s_nav.view == SLANG_VIEW_LETTER);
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

/* LVGL 定时器回调，运行于 LVGL 任务：调光、读电量、轮播提示，不需要再取锁。 */
static void tick(lv_timer_t *timer) {
    (void)timer;
    slang_power_advance(&s_power, TICK_MS);
    bsp_display_backlight(slang_power_backlight(&s_power));
    if (++s_soc_tick >= SOC_PERIOD_TICKS) {
        s_soc_tick = 0u;
        const int before = s_soc;
        battery_refresh();
        if (before != s_soc) refresh_battery_text();
    }
    if (slang_power_should_sleep(&s_power)) {
        enter_sleep();
    } else if (s_root && s_nav.view == SLANG_VIEW_LIST && ++s_hint_tick >= HINT_PERIOD_TICKS) {
        s_hint_tick = 0u;
        s_hint_step = (uint8_t)((s_hint_step + 1u) % LIST_HINT_COUNT);
        lv_label_set_text(s_hint2, LIST_HINTS[s_hint_step]);
    }
}

/* 按键分发，调用方已持有 bsp_lvgl_lock。手势语义见 slang_nav.h。 */
static void handle_key(int button, int event) {
    slang_power_activity(&s_power);
    bsp_display_backlight(SLANG_BACKLIGHT_ACTIVE);
    const bool up = button == BSP_BTN_UP;
    const bool down = button == BSP_BTN_DOWN;
    const bool ok = button == BSP_BTN_OK;
    const bool click = event == BSP_BTN_CLICK;
    const bool hold = event == BSP_BTN_LONG;

    if (s_nav.view == SLANG_VIEW_LIST) {
        if (click) slang_nav_move(&s_nav, up ? -1 : 1);   /* DOWN 与 OK 都翻下一条 */
        else if (hold && ok) slang_nav_open_letters(&s_nav);
        else if (hold && down) slang_nav_open_categories(&s_nav);
        else if (hold && up) slang_nav_jump_letter(&s_nav);
        else return;
    } else {
        if (click && ok) slang_nav_confirm(&s_nav);
        else if (click) slang_nav_cursor_move(&s_nav, up ? -1 : 1);
        else if (hold && ok) slang_nav_clear(&s_nav);
        else return;
    }
    render();
}

static void key_task(void *arg) {
    (void)arg;
    slang_key_t key;
    while (xQueueReceive(s_keys, &key, portMAX_DELAY) == pdTRUE) {
        if (!bsp_lvgl_lock(300)) continue;
        handle_key(key.button, key.event);
        bsp_lvgl_unlock();
    }
}

void slang_button_event(int button, int event) {
    slang_key_t key = {.button = button, .event = event};
    if (s_keys) (void)xQueueSend(s_keys, &key, 0);
}

static void button_callback(bsp_btn_t button, bsp_btn_ev_t event, void *user) {
    (void)user;
    extern void on_key(int button, int event);
    on_key((int)button, (int)event);
}

esp_err_t slang_app_start(void) {
    slang_power_reset(&s_power);
    slang_nav_home(&s_nav);
    s_battery_ok = bsp_battery_init() == ESP_OK;
    battery_refresh();
    (void)bsp_audio_init();
    (void)bsp_audio_sleep();

    s_keys = xQueueCreate(8, sizeof(slang_key_t));
    if (!s_keys || xTaskCreate(key_task, "slang_keys", 4096, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    if (bsp_button_init(button_callback, NULL) != ESP_OK) return ESP_FAIL;
    if (!bsp_lvgl_lock(1000)) return ESP_ERR_TIMEOUT;

    s_root = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(C_BG), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_pad_all(s_root, 0, LV_PART_MAIN);

    s_top_l = add_label(s_root, SLANG_TOP_LEFT_W, &slang_font_16, C_ACCENT);
    lv_obj_align(s_top_l, LV_ALIGN_TOP_LEFT, SLANG_TOP_LEFT_X, SLANG_TOP_Y);
    s_top_r = add_label(s_root, SLANG_TOP_RIGHT_W, &slang_font_16, C_DIM);
    lv_obj_align(s_top_r, LV_ALIGN_TOP_RIGHT, SLANG_TOP_RIGHT_EDGE - SLANG_SCREEN_W, SLANG_TOP_Y);
    lv_obj_set_style_text_align(s_top_r, LV_TEXT_ALIGN_RIGHT, 0);

    s_card = add_panel(s_root, SLANG_CARD_X, SLANG_CARD_Y, SLANG_CARD_W, SLANG_CARD_H,
                       16, C_CARD, C_TRACK);

    s_title = add_label(s_card, SLANG_TEXT_W, &slang_font_20, C_INK);
    lv_obj_align(s_title, LV_ALIGN_TOP_LEFT, SLANG_PAD_X, SLANG_TITLE_Y);
    s_meta = add_label(s_card, SLANG_TEXT_W, &slang_font_16, C_DIM);
    lv_obj_align(s_meta, LV_ALIGN_TOP_LEFT, SLANG_PAD_X, SLANG_META_Y);

    s_well = add_panel(s_card, SLANG_WELL_X, SLANG_WELL_Y, SLANG_WELL_W, SLANG_WELL_H,
                       12, C_BG, C_TRACK);
    s_gloss = add_label(s_well, SLANG_GLOSS_W, &slang_font_16, C_INK);
    lv_obj_align(s_gloss, LV_ALIGN_TOP_LEFT, SLANG_WELL_PAD_X, SLANG_GLOSS_Y_ONE);

    s_chip = add_panel(s_card, SLANG_PAD_X, SLANG_CHIP_Y, 60, SLANG_CHIP_H,
                       SLANG_CHIP_H / 2, 0, C_ACCENT);
    s_chip_text = add_label(s_chip, LV_SIZE_CONTENT, &slang_font_16, C_ACCENT);
    lv_obj_center(s_chip_text);
    s_short = add_label(s_card, SLANG_ROW_W, &slang_font_16, C_DIM);
    lv_obj_align(s_short, LV_ALIGN_TOP_LEFT, SLANG_PAD_X,
                 SLANG_CHIP_Y + (SLANG_CHIP_H - SLANG_LINE_H_16) / 2);

    s_big = add_label(s_card, SLANG_TEXT_W, &slang_font_20, C_ACCENT);
    lv_obj_align(s_big, LV_ALIGN_TOP_MID, 0, SLANG_PICK_BIG_Y);
    lv_obj_set_style_text_align(s_big, LV_TEXT_ALIGN_CENTER, 0);
    s_sub = add_label(s_card, SLANG_TEXT_W, &slang_font_16, C_DIM);
    lv_obj_align(s_sub, LV_ALIGN_TOP_MID, 0, SLANG_PICK_SUB_Y);
    lv_obj_set_style_text_align(s_sub, LV_TEXT_ALIGN_CENTER, 0);
    s_samples = add_label(s_card, SLANG_TEXT_W, &slang_font_16, C_INK);
    lv_obj_align(s_samples, LV_ALIGN_TOP_MID, 0, SLANG_PICK_SAMPLES_Y);
    lv_obj_set_style_text_align(s_samples, LV_TEXT_ALIGN_CENTER, 0);

    s_hint1 = add_label(s_root, SLANG_HINT1_W, &slang_font_16, C_DIM);
    lv_obj_align(s_hint1, LV_ALIGN_TOP_LEFT, SLANG_HINT_X, SLANG_HINT1_Y);
    s_hint2 = add_label(s_root, SLANG_HINT2_W, &slang_font_16, C_DIM);
    lv_obj_align(s_hint2, LV_ALIGN_TOP_LEFT, SLANG_HINT_X, SLANG_HINT2_Y);

    refresh_battery_text();
    render();
    lv_screen_load(s_root);
    s_timer = lv_timer_create(tick, TICK_MS, NULL);
    bsp_lvgl_unlock();
    ESP_LOGI(TAG, "离线梗词典就绪 entries=%u cats=%u", (unsigned)slang_count(), (unsigned)SLANG_CAT_COUNT);
    return ESP_OK;
}
