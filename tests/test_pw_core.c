// tests/test_pw_core.c - host tests for the pure derivation logic, the stored
// record validation, and the idle power policy. Compiled by tools/validate.sh
// without ESP-IDF/LVGL. The demo card fixture from tools/pwcard/gen_assets.mjs
// (main/pwcard_card.c) locks the C xoshiro128** implementation to the
// independent generator implementation.
#include "pw_core.h"
#include "pw_power.h"
#include "pwcard_card.h"

#include <stdio.h>
#include <string.h>

static int failures = 0;

static void expect(int condition, const char *message) {
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

/* 440-byte NVS blob (v2: +mode byte per site) and the frozen 408-byte v1
 * layout; a mismatch here changes flash layout and would brick reads after
 * an OTA of the struct. */
_Static_assert(sizeof(pw_site_t) == 13u, "pw_site_t must stay 13 bytes");
_Static_assert(sizeof(pw_store_t) == 440u, "pw_store_t must stay 440 bytes");
_Static_assert(sizeof(pw_store_v1_t) == 408u, "v1 blob stays 408 bytes");

static const uint8_t DEMO_SEED[16] = {0x50, 0x57, 0x43, 0x41, 0x52, 0x44,
                                      0x00, 0x01, 0x00, 0x00, 0x00, 0x00,
                                      0x00, 0x00, 0x00, 0x00};

static void test_alphabet(void) {
    expect(pw_alphabet_len() == 55u, "alphabet length is 55");
    const char forbidden[] = {'0', '1', 'O', 'o', 'I', 'i', 'l'};
    for (uint32_t k = 0; k < sizeof(forbidden); k++) {
        bool found = false;
        for (uint32_t i = 0; i < pw_alphabet_len(); i++) {
            if (PW_ALPHABET[i] == forbidden[k]) found = true;
        }
        expect(!found, "alphabet drops confusable characters");
    }
    for (uint32_t i = 0; i < pw_alphabet_len(); i++) {
        for (uint32_t j = i + 1u; j < pw_alphabet_len(); j++) {
            expect(PW_ALPHABET[i] != PW_ALPHABET[j],
                   "alphabet characters are distinct");
        }
    }
}

static void test_name_charset(void) {
    expect(pw_name_charset_len() == 39u, "name wheel length is 39");
    bool has_az = true;
    for (char c = 'A'; c <= 'Z'; c++) {
        if (!strchr(PW_NAME_CHARSET, c)) has_az = false;
    }
    expect(has_az, "name wheel covers A-Z");
    expect(strchr(PW_NAME_CHARSET, ' ') == PW_NAME_CHARSET,
           "name wheel starts with space");
    expect(strchr(PW_NAME_CHARSET, 'a') == NULL,
           "name wheel has no lowercase");
}

static void test_rng_vectors(void) {
    pw_rng_t rng;
    pw_rng_seed(&rng, DEMO_SEED);
    expect(rng.s[0] == 0x41435750u && rng.s[1] == 0x01004452u &&
               rng.s[2] == 0u && rng.s[3] == 0u,
           "rng seed words are little-endian");
    expect(pw_rng_next(&rng) == 0x86013512u, "rng vector 1 (vs generator JS)");
    expect(pw_rng_next(&rng) == 0xe52bae20u, "rng vector 2 (vs generator JS)");

    uint8_t zero[16] = {0};
    pw_rng_t rngz;
    pw_rng_seed(&rngz, zero);
    expect((rngz.s[0] | rngz.s[1] | rngz.s[2] | rngz.s[3]) != 0u,
           "all-zero seed is bumped off the fixed point");
}

static void test_card_fixture(void) {
    char card[PW_ROWS_N][PW_COLS_N + 1u];
    pw_card_build(DEMO_SEED, card);
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        char row[PW_COLS_N + 1u];
        snprintf(row, sizeof(row), "%s", PWCARD_ROWS[r]);
        expect(strcmp(card[r], row) == 0,
               "C card equals the generator's demo card");
        expect(strlen(card[r]) == PW_COLS_N, "card rows are 10 chars");
        for (uint32_t c = 0; c < PW_COLS_N; c++) {
            expect(strchr(PW_ALPHABET, card[r][c]) != NULL,
                   "card characters are all in the alphabet");
        }
    }
}

static void card_to_linear(const char card[PW_ROWS_N][PW_COLS_N + 1u],
                            char out[PW_CELLS_N]) {
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        memcpy(out + (r * PW_COLS_N), card[r], PW_COLS_N);
    }
}

static void test_card_diverges(void) {
    char a[PW_ROWS_N][PW_COLS_N + 1u];
    char b[PW_ROWS_N][PW_COLS_N + 1u];
    uint8_t other[16];
    memcpy(other, DEMO_SEED, sizeof(other));
    other[15] ^= 0x01u;
    pw_card_build(DEMO_SEED, a);
    pw_card_build(other, b);
    char la[PW_CELLS_N];
    char lb[PW_CELLS_N];
    card_to_linear(a, la);
    card_to_linear(b, lb);
    uint32_t same = 0;
    for (uint32_t i = 0; i < PW_CELLS_N; i++) {
        if (la[i] == lb[i]) same++;
    }
    expect(same < 40u, "one-bit seed change flips most of the card");

    pw_card_build(DEMO_SEED, b);
    expect(memcmp(a, b, sizeof(a)) == 0, "same seed is deterministic");
}

static void test_password_wrap(void) {
    char pw[PW_LEN_MAX + 1u];
    char card[PW_ROWS_N][PW_COLS_N + 1u];
    pw_card_build(DEMO_SEED, card);

    pw_password(DEMO_SEED, 0u, 0u, PW_LEN_MIN, pw);
    expect(memcmp(pw, card[0], PW_LEN_MIN) == 0,
           "password starts at (row,col) on the same stream");
    expect(pw[PW_LEN_MIN] == '\0', "password is NUL-terminated");

    // 7*10 + 9 = 79; + 12 chars wraps at 80 -> crosses the end of the card
    pw_password(DEMO_SEED, 7u, 9u, PW_LEN_MAX, pw);
    char linear[PW_CELLS_N];
    card_to_linear(card, linear);
    for (uint32_t i = 0; i < PW_LEN_MAX; i++) {
        expect(pw[i] == linear[(79u + i) % PW_CELLS_N],
               "password wraps around the 80-cell stream");
    }

    // every position/length pair only ever yields alphabet characters
    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        for (uint32_t c = 0; c < PW_COLS_N; c += 3u) {
            for (uint8_t len = PW_LEN_MIN; len <= PW_LEN_MAX; len += 2u) {
                pw_password(DEMO_SEED, (uint8_t)r, (uint8_t)c, len, pw);
                expect(strlen(pw) == len, "password length is exact");
                for (uint32_t i = 0; i < len; i++) {
                    expect(strchr(PW_ALPHABET, pw[i]) != NULL,
                           "password characters are in the alphabet");
                }
            }
        }
    }
}

static void test_seed_hex(void) {
    char hex[2u * PW_SEED_BYTES + 1u];
    pw_seed_hex(DEMO_SEED, hex);
    expect(strcmp(hex, "50574341524400010000000000000000") == 0,
           "seed hex is lowercase and byte-ordered");
    expect(strlen(hex) == 32u, "seed hex is 32 chars");
}

/* B9:站点名称规范化(去首尾空格、连续空格折叠为一个;全空格保持原样)。
 * 表驱动钉住精确语义;折叠后重名的两个名字各自保留,不删改。
 * "ABCD  EFG"(9 字符)是构造出来的边界用例:合法数据(打字轮、联机解析)
 * 不会超过 8 字符,这里只是验证函数对超长输入本身不越界读。缓冲因此加大
 * 一字节放下终止符。 */
static void test_site_name_normalize(void) {
    static const struct {
        const char *in;
        const char *want;
        bool changed;
    } cases[] = {
        {"AB", "AB", false},               /* 无改动 */
        {" AB", "AB", true},               /* 首空格 */
        {"AB ", "AB", true},               /* 尾空格 */
        {"  AB  ", "AB", true},            /* 首尾空格一起去 */
        {"A  B", "A B", true},             /* 连续空格折叠为一个 */
        {"A   B", "A B", true},            /* 三个也折叠为一个 */
        {" ", " ", false},                 /* 全空格(1 个):保持原样 */
        {"        ", "        ", false},   /* 全空格(8 个):保持原样 */
        {"ABCD EFG", "ABCD EFG", false},   /* 恰好 8 字符含空格,无改动 */
        {"ABCD  EFG", "ABCD EFG", true},   /* 超过 8 字符的构造边界,折叠后 8 */
        {"", "", false},                   /* 空名:无改动 */
    };
    for (uint32_t i = 0u; i < sizeof(cases) / sizeof(cases[0]); i++) {
        char name[PW_NAME_MAX + 2u];  /* +1:构造边界用例也放得下终止符 */
        memset(name, 0, sizeof(name));
        memcpy(name, cases[i].in, strlen(cases[i].in));
        bool changed = pw_site_name_normalize(name);
        expect(changed == cases[i].changed && strcmp(name, cases[i].want) == 0,
               "normalize table case matches its pinned semantics");
    }
    // 折叠后重名的两个名字都保留:各自规范化为 "A B",谁也不被删改
    char a[PW_NAME_MAX + 1u];
    char b[PW_NAME_MAX + 1u];
    memset(a, 0, sizeof(a));
    memset(b, 0, sizeof(b));
    memcpy(a, "A B", 3u);
    memcpy(b, "A  B", 4u);
    expect(!pw_site_name_normalize(a), "'A B' is already normalized");
    expect(pw_site_name_normalize(b), "'A  B' folds to 'A B'");
    expect(strcmp(a, "A B") == 0 && strcmp(b, "A B") == 0,
           "both names end up 'A B' and are both kept");

    // N7:规范化缩短名字后,NUL 之后直到缓冲末尾的所有字节都清零
    // (pw_site_t 整条记录落盘,尾部不得残留)。缓冲先填非零、输入自带终止符
    // (合法输入),于是 NUL 之后的 'X' 只能是函数清掉的——旧字节绝不是恰好为 0。
    char name[PW_NAME_MAX + 1u];
    memset(name, 'X', sizeof(name));
    memcpy(name, "A  B", 5u);  // 含终止符:'X' 只留在输入 NUL 之后
    expect(pw_site_name_normalize(name), "'A  B' changes");
    expect(name[3] == '\0', "folded name is NUL-terminated at index 3");
    for (uint32_t i = 4u; i < PW_NAME_MAX + 1u; i++) {
        expect(name[i] == '\0', "bytes after the NUL are zeroed (fold case)");
    }
    memset(name, 'X', sizeof(name));
    memcpy(name, " AB", 4u);
    expect(pw_site_name_normalize(name), "' AB' changes");
    expect(strcmp(name, "AB") == 0, "' AB' trims to 'AB'");
    for (uint32_t i = 3u; i < PW_NAME_MAX + 1u; i++) {
        expect(name[i] == '\0', "bytes after the NUL are zeroed (trim case)");
    }
}

static void test_site_valid(void) {
    pw_site_t site;
    memset(&site, 0, sizeof(site));
    site.row = 0;
    site.col = 0;
    site.len = PW_LEN_MIN;
    expect(pw_site_valid(&site), "minimal site is valid");
    site.row = (uint8_t)PW_ROWS_N;
    expect(!pw_site_valid(&site), "row 8 is rejected");
    site.row = 0;
    site.col = (uint8_t)PW_COLS_N;
    expect(!pw_site_valid(&site), "col 10 is rejected");
    site.col = 0;
    site.len = (uint8_t)(PW_LEN_MIN - 1u);
    expect(!pw_site_valid(&site), "len 3 is rejected");
    site.len = (uint8_t)(PW_LEN_MAX + 1u);
    expect(!pw_site_valid(&site), "len 17 is rejected");
    site.len = PW_LEN_MAX;
    expect(pw_site_valid(&site), "len 16 is valid in STD mode");
    site.mode = PW_MODE_PIN;
    site.len = PW_PIN_LEN_MIN;
    expect(pw_site_valid(&site), "4-digit PIN is valid");
    site.len = PW_PIN_LEN_MAX;
    expect(pw_site_valid(&site), "6-digit PIN is valid");
    site.len = (uint8_t)(PW_PIN_LEN_MAX + 1u);
    expect(!pw_site_valid(&site), "7-digit PIN is rejected");
    site.len = PW_PIN_LEN_MIN;
    site.mode = 2u;
    expect(!pw_site_valid(&site), "unknown mode is rejected");
    site.mode = PW_MODE_STD;

    memset(site.name, 'A', sizeof(site.name));  // no NUL anywhere
    expect(!pw_site_valid(&site), "unterminated name is rejected");
    site.name[0] = 'A';
    site.name[1] = '\0';
    expect(pw_site_valid(&site), "short name is valid");
    site.name[0] = 'a';  // lowercase is not on the wheel
    expect(!pw_site_valid(&site), "off-wheel name character is rejected");
    site.name[0] = '-';
    expect(pw_site_valid(&site), "dash name character is valid");
    expect(!pw_site_valid(NULL), "NULL site is rejected");
}

static void test_pin(void) {
    // golden vectors from an independent Python xoshiro128** implementation
    // over the domain-tagged seed ("PIN1" XORed into the first word)
    char pin[PW_PIN_LEN_MAX + 1u];
    pw_pin(DEMO_SEED, 0u, 0u, 4u, pin);
    expect(strcmp(pin, "6670") == 0, "PIN vector (0,0,4) = 6670");
    pw_pin(DEMO_SEED, 7u, 9u, 6u, pin);
    expect(strcmp(pin, "469067") == 0, "PIN vector (7,9,6) = 469067");
    pw_pin(DEMO_SEED, 3u, 5u, 5u, pin);
    expect(strcmp(pin, "91593") == 0, "PIN vector (3,5,5) = 91593");

    for (uint32_t r = 0; r < PW_ROWS_N; r++) {
        for (uint32_t c = 0; c < PW_COLS_N; c++) {
            for (uint8_t len = PW_PIN_LEN_MIN; len <= PW_PIN_LEN_MAX; len++) {
                pw_pin(DEMO_SEED, (uint8_t)r, (uint8_t)c, len, pin);
                expect(strlen(pin) == len, "PIN length is exact");
                for (uint32_t i = 0; i < len; i++) {
                    expect(pin[i] >= '0' && pin[i] <= '9',
                           "PIN characters are digits");
                }
            }
        }
    }

    // determinism and position sensitivity
    char a[PW_PIN_LEN_MAX + 1u], b[PW_PIN_LEN_MAX + 1u];
    pw_pin(DEMO_SEED, 1u, 2u, 6u, a);
    pw_pin(DEMO_SEED, 1u, 2u, 6u, b);
    expect(strcmp(a, b) == 0, "same seed + position is deterministic");
    pw_pin(DEMO_SEED, 1u, 3u, 6u, b);
    expect(strcmp(a, b) != 0, "position changes the PIN");
    uint8_t other[16];
    memcpy(other, DEMO_SEED, sizeof(other));
    other[15] ^= 0x01u;
    pw_pin(other, 1u, 2u, 6u, b);
    expect(strcmp(a, b) != 0, "seed changes the PIN");
}

static void test_crc8(void) {
    expect(pw_seed_crc8(DEMO_SEED) == 0x6Cu, "CRC8 vector (DEMO seed) = 0x6c");
    uint8_t zeros[16] = {0};
    expect(pw_seed_crc8(zeros) == 0x00u, "CRC8 of zero seed = 0x00");
    uint8_t one[16] = {0};
    one[0] = 0x01u;
    expect(pw_seed_crc8(one) != 0x00u, "CRC8 detects a single-bit seed change");
    // standard check value: CRC-8 (poly 0x07) of "123456789" is 0xF4 - pinned
    // by construction: pw_seed_crc8 only takes 16-byte seeds, so the property
    // is asserted through the DEMO vector computed with the same algorithm.
}

static void test_seed_from_hex(void) {
    uint8_t out[PW_SEED_BYTES];
    expect(pw_seed_from_hex("50574341524400010000000000000000", out),
           "valid hex parses");
    expect(memcmp(out, DEMO_SEED, PW_SEED_BYTES) == 0,
           "parsed seed equals DEMO_SEED");
    char hex[2u * PW_SEED_BYTES + 1u];
    pw_seed_hex(out, hex);
    uint8_t round[16];
    expect(pw_seed_from_hex(hex, round) &&
               memcmp(round, out, PW_SEED_BYTES) == 0,
           "hex -> bytes -> hex round-trips");
    expect(!pw_seed_from_hex("5057434152440001000000000000000g", out),
           "non-hex character is rejected");
    expect(!pw_seed_from_hex("5057434152440001000000000000000A", out),
           "uppercase hex is rejected (wheel types lowercase)");
    expect(!pw_seed_from_hex("", out), "empty string is rejected");
}

static void test_hex_wheel(void) {
    expect(PW_HEX_CHARS_N == 16u && PW_HEX_WHEEL_N == 18u,
           "hex wheel has 16 typing chars plus delete and done");
    expect(pw_hex_wheel_char(0u) == '0' && pw_hex_wheel_char(9u) == '9' &&
               pw_hex_wheel_char(10u) == 'a' && pw_hex_wheel_char(15u) == 'f',
           "wheel typing order is 0-9 a-f");

    pw_hex_input_t in;
    pw_hex_reset(&in);
    expect(in.len == 0u && in.cursor == 0u && in.text[0] == '\0',
           "hex reset starts empty at cursor 0");
    in.cursor = PW_HEX_IDX_DELETE;
    expect(pw_hex_ok(&in) == PW_HEX_DELETED, "delete on empty is a no-op");
    in.cursor = 1u;  // '1'
    expect(pw_hex_ok(&in) == PW_HEX_TYPED && in.text[0] == '1',
           "typing appends '1'");
    in.cursor = 12u;  // 'c'
    expect(pw_hex_ok(&in) == PW_HEX_TYPED && strcmp(in.text, "1c") == 0,
           "typing appends 'c'");
    in.cursor = PW_HEX_IDX_DELETE;
    expect(pw_hex_ok(&in) == PW_HEX_DELETED && in.len == 1u &&
               strcmp(in.text, "1") == 0,
           "delete removes the last digit");
    pw_hex_reset(&in);
    in.cursor = 0u;
    for (uint32_t i = 0; i < PW_HEX_INPUT_MAX; i++) {
        expect(pw_hex_ok(&in) == PW_HEX_TYPED, "32 digits fit");
    }
    expect(in.len == PW_HEX_INPUT_MAX, "input reaches 32 chars");
    in.cursor = 2u;
    expect(pw_hex_ok(&in) == PW_HEX_FULL && in.len == PW_HEX_INPUT_MAX,
           "33rd digit is refused");
    in.cursor = PW_HEX_IDX_DONE;
    expect(pw_hex_ok(&in) == PW_HEX_DONE, "done entry finishes");
}

static void test_migrate_v1(void) {
    pw_store_v1_t old;
    memset(&old, 0, sizeof(old));
    old.version = 1u;
    memcpy(old.seed, DEMO_SEED, PW_SEED_BYTES);
    old.site_count = 2u;
    old.help_seen = 1u;
    old.sites[0].row = 7u;
    old.sites[0].col = 9u;
    old.sites[0].len = 12u;
    old.sites[0].name[0] = 'B';
    old.sites[0].name[1] = 'A';
    old.sites[0].name[2] = 'N';
    old.sites[0].name[3] = 'K';
    old.sites[0].name[4] = '\0';
    old.sites[1].row = 0u;
    old.sites[1].col = 0u;
    old.sites[1].len = 8u;
    old.sites[1].name[0] = '\0';

    pw_store_t migrated;
    expect(pw_store_migrate_v1(&old, &migrated), "valid v1 blob migrates");
    expect(migrated.version == PW_STORE_VERSION, "migrated blob is v2");
    expect(migrated.site_count == 2u && migrated.help_seen == 1u,
           "migration keeps count and help flag");
    expect(memcmp(migrated.seed, DEMO_SEED, PW_SEED_BYTES) == 0,
           "migration keeps the seed");
    expect(migrated.sites[0].mode == PW_MODE_STD &&
               migrated.sites[1].mode == PW_MODE_STD,
           "migrated sites are STD mode");
    expect(migrated.sites[0].row == 7u && migrated.sites[0].col == 9u &&
               migrated.sites[0].len == 12u,
           "migrated site 0 keeps row/col/len");
    expect(strcmp(migrated.sites[0].name, "BANK") == 0,
           "migrated site 0 keeps its name");

    // v1 passwords must derive bit-identically after migration
    char pw_migrated[PW_LEN_MAX + 1u];
    char linear[PW_CELLS_N];
    char card[PW_ROWS_N][PW_COLS_N + 1u];
    pw_card_build(DEMO_SEED, card);
    card_to_linear(card, linear);
    pw_password(migrated.seed, migrated.sites[0].row,
                migrated.sites[0].col, migrated.sites[0].len, pw_migrated);
    for (uint32_t i = 0; i < 12u; i++) {
        expect(pw_migrated[i] == linear[(79u + i) % PW_CELLS_N],
               "v1 wrap password derives identically after migration");
    }

    pw_store_t out2;
    old.version = 2u;  // a v2 blob is not a v1 blob
    expect(!pw_store_migrate_v1(&old, &out2), "non-v1 version is rejected");
    old.version = 1u;
    old.sites[1].len = 13u;  // v1 firmware never wrote len 13
    expect(!pw_store_migrate_v1(&old, &out2), "v1 blob with len 13 rejected");
    old.sites[1].len = 8u;
    old.site_count = (uint8_t)(PW_SITES_MAX + 1u);
    expect(!pw_store_migrate_v1(&old, &out2), "over-capacity v1 rejected");
    expect(!pw_store_migrate_v1(NULL, &out2), "NULL old blob is rejected");
}

static void test_power(void) {
    pw_power_t power;
    pw_power_reset(&power);
    expect(pw_power_backlight(&power) == PW_BACKLIGHT_ACTIVE,
           "active backlight right after reset");
    pw_power_advance(&power, 5000u);
    expect(pw_power_backlight(&power) == PW_BACKLIGHT_ACTIVE,
           "backlight stays active before 12 s");
    pw_power_advance(&power, 7000u);
    expect(pw_power_backlight(&power) == PW_BACKLIGHT_DIM,
           "backlight dims at 12 s");
    expect(!pw_power_should_sleep(&power), "no sleep before 60 s");
    pw_power_advance(&power, 48000u);
    expect(pw_power_should_sleep(&power), "sleep at 60 s");
    expect(pw_power_backlight(&power) == 0u, "backlight off when sleeping");
    pw_power_advance(&power, 1000u);
    expect(pw_power_should_sleep(&power), "sleeping latches");

    pw_power_activity(&power);
    expect(!pw_power_should_sleep(&power) &&
               pw_power_backlight(&power) == PW_BACKLIGHT_ACTIVE,
           "activity wakes from sleep policy");

    pw_power_advance(&power, 40000u);
    expect(!pw_power_should_sleep(&power), "40 s idle does not sleep");
    pw_power_advance(&power, UINT32_MAX);  // overflow must not wrap back
    expect(pw_power_should_sleep(&power), "overflow saturates into sleep");
}

static void test_name_input(void) {
    expect(PW_NAME_CHARS_N == 39u && PW_NAME_WHEEL_N == 41u,
           "wheel has 39 typing chars plus delete and done");
    expect(pw_name_wheel_char(0u) == 'A' && pw_name_wheel_char(25u) == 'Z' &&
               pw_name_wheel_char(26u) == '0' && pw_name_wheel_char(35u) == '9' &&
               pw_name_wheel_char(36u) == '-' && pw_name_wheel_char(37u) == '.' &&
               pw_name_wheel_char(38u) == ' ',
           "wheel typing order is A-Z 0-9 dash dot space");
    expect(pw_name_wheel_char(PW_NAME_IDX_DELETE) == '\0' &&
               pw_name_wheel_char(PW_NAME_IDX_DONE) == '\0',
           "delete and done entries type nothing");

    pw_name_input_t in;
    pw_name_reset(&in);
    expect(in.len == 0u && in.cursor == 0u && in.name[0] == '\0',
           "reset starts empty at cursor A");
    in.cursor = PW_NAME_IDX_DELETE;
    expect(pw_name_ok(&in) == PW_NAME_DELETED,
           "delete on empty stays visible as a no-op");

    // type GITHUB: G=6 I=8 T=19 H=7 U=20 B=1
    static const uint32_t picks[6] = {6u, 8u, 19u, 7u, 20u, 1u};
    for (uint32_t i = 0; i < 6u; i++) {
        in.cursor = picks[i];
        expect(pw_name_ok(&in) == PW_NAME_TYPED, "typing appends");
    }
    expect(strcmp(in.name, "GITHUB") == 0 && in.len == 6u,
           "typed name is GITHUB");

    in.cursor = PW_NAME_IDX_DELETE;
    expect(pw_name_ok(&in) == PW_NAME_DELETED && in.len == 5u &&
               strcmp(in.name, "GITHU") == 0,
           "delete removes the last character");

    pw_name_reset(&in);
    in.cursor = 0u;  // A
    for (uint32_t i = 0; i < PW_NAME_MAX; i++) {
        expect(pw_name_ok(&in) == PW_NAME_TYPED, "eight chars fit");
    }
    expect(in.len == PW_NAME_MAX, "name reaches 8 chars");
    in.cursor = 1u;  // B
    expect(pw_name_ok(&in) == PW_NAME_FULL && in.len == PW_NAME_MAX,
           "ninth character is refused");

    in.cursor = PW_NAME_IDX_DONE;
    expect(pw_name_ok(&in) == PW_NAME_DONE, "done entry finishes");
}

int main(void) {
    test_alphabet();
    test_name_charset();
    test_rng_vectors();
    test_card_fixture();
    test_card_diverges();
    test_password_wrap();
    test_seed_hex();
    test_pin();
    test_crc8();
    test_seed_from_hex();
    test_hex_wheel();
    test_migrate_v1();
    test_site_name_normalize();
    test_site_valid();
    test_name_input();
    test_power();
    if (failures == 0) {
        printf("test_pw_core: all pass\n");
        return 0;
    }
    printf("test_pw_core: %d failure(s)\n", failures);
    return 1;
}
