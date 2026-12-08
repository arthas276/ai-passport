#include "otp_view.h"

#include <string.h>

/* Everything here is plain arithmetic so the host tests in
 * tests/test_otp_view.c run without LVGL, ESP-IDF, or a device. */

unsigned otp_view_list_keep(unsigned first, unsigned count, unsigned selected, unsigned rows)
{
    if (count == 0u || rows == 0u) return 0u;
    if (count <= rows) return 0u;
    if (selected >= count) selected = count - 1u;   /* 越界选择夹回，保证不崩溃 */
    if (first + rows > count) first = count - rows; /* count 缩小后夹紧窗口 */
    if (selected < first) return selected;          /* 向上越界：首行回退 */
    if (selected >= first + rows) return selected - rows + 1u; /* 向下越界：首行跟进 */
    return first;                                   /* 窗口内不动 */
}

unsigned otp_view_move(unsigned index, unsigned count, int dir)
{
    if (count == 0u) return 0u;
    if (dir > 0) return (index + 1u) % count;
    if (dir < 0) return (index + count - 1u) % count;
    return index % count;
}

unsigned otp_view_first_fit(const unsigned *widths, unsigned n, unsigned max_w)
{
    if (n == 0u) return 0u;
    for (unsigned i = 0u; i < n; ++i) {
        if (widths[i] <= max_w) return i;
    }
    return n - 1u;
}

bool otp_view_last5(unsigned remain)
{
    return remain <= OTP_VIEW_LAST5_SEC;
}

unsigned otp_view_bar_width(unsigned remain, unsigned period, unsigned track_w, unsigned min_w)
{
    if (period == 0u || remain == 0u) return 0u; /* 空条，绝不除零 */
    if (remain > period) remain = period;        /* 越界剩余按满条处理 */
    unsigned width = (track_w * remain) / period;
    if (width < min_w) width = min_w; /* remain > 0 时至少留一条可见填充 */
    return width;
}

size_t otp_view_mask_code(const char *grouped, char *out, size_t cap)
{
    static const char BULLET[] = "\xE2\x80\xA2"; /* U+2022 */
    size_t used = 0u;

    if (cap == 0u || out == NULL) return 0u;
    if (grouped == NULL) grouped = "";
    for (const char *p = grouped; *p != '\0'; ++p) {
        size_t len = (*p >= '0' && *p <= '9') ? 3u : 1u;
        if (used + len >= cap) break; /* 至少留 1 字节给 NUL，圆点不拆半 */
        if (len == 3u) {
            out[used++] = BULLET[0];
            out[used++] = BULLET[1];
            out[used++] = BULLET[2];
        } else {
            out[used++] = *p;
        }
    }
    out[used] = '\0';
    return used;
}

size_t otp_view_head_ellipsis(const char *text, size_t max_chars, char *out, size_t cap)
{
    if (cap == 0u || out == NULL) return 0u;
    if (text == NULL) text = "";
    size_t len = strlen(text);
    size_t avail = cap - 1u;

    if (len <= max_chars && len <= avail) {
        if (len > 0u) memcpy(out, text, len);
        out[len] = '\0';
        return len;
    }

    size_t limit = max_chars < avail ? max_chars : avail;
    if (limit < 3u) {
        for (size_t i = 0u; i < limit; ++i) out[i] = '.';
        out[limit] = '\0';
        return limit;
    }

    size_t keep = limit - 3u;
    if (keep > 0u) memcpy(out, text, keep);
    out[keep] = '.';
    out[keep + 1u] = '.';
    out[keep + 2u] = '.';
    out[limit] = '\0';
    return limit;
}

size_t otp_view_tail_window(const char *text, size_t max_chars, char *out, size_t cap)
{
    if (cap == 0u || out == NULL) return 0u;
    if (text == NULL) text = "";
    size_t len = strlen(text);
    size_t avail = cap - 1u;

    if (len <= max_chars && len <= avail) {
        if (len > 0u) memcpy(out, text, len);
        out[len] = '\0';
        return len;
    }

    size_t limit = max_chars < avail ? max_chars : avail;
    if (limit < 3u) {
        for (size_t i = 0u; i < limit; ++i) out[i] = '.';
        out[limit] = '\0';
        return limit;
    }

    size_t keep = limit - 3u;
    out[0] = '.';
    out[1] = '.';
    out[2] = '.';
    if (keep > 0u) memcpy(out + 3u, text + (len - keep), keep);
    out[limit] = '\0';
    return limit;
}
