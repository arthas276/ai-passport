#pragma once

/* 屏上文案表：字体生成（tools/build_slang_font.py）和布局测试都读这份表，改文案只改这里。
 * 提示行按家族写法：键名 + 空格 + 动作。上屏宽度由 tests/test_slang_view.c 与
 * tests/test_slang_layout.py 核：上行不超过 208px，下行不超过 136px。 */

#define SLANG_T_APP "梗词典"
#define SLANG_T_UNIT "条"
#define SLANG_T_SEPARATOR " · "
#define SLANG_T_HINT_BROWSE "上下 翻词条 · OK 下一条"
#define SLANG_T_HINT_LETTER "长按 OK 选首字母"
#define SLANG_T_HINT_CATEGORY "长按 ↓ 选分类"
#define SLANG_T_HINT_JUMP "长按 ↑ 换首字母"
#define SLANG_T_PICK_LETTER "上下 选字母 · OK 确定"
#define SLANG_T_PICK_CATEGORY "上下 选分类 · OK 确定"
#define SLANG_T_PICK_BACK "长按 OK 回到全部"
#define SLANG_T_LETTER_SUB "只看这个字母开头的词"
