#include "slang_core.h"

#include <stdio.h>
#include <string.h>

#include "slang_ui_text.h"

/* 离线缩小版。每条都是给这块屏写的短说明，不是某本现成词典的摘录。
 * 只收仍常见、三键也能翻到的说法，不追当天热搜。
 * 条目按分类成段（cat），段序与 slang_cat_t 一致；只收仍常见、不追热搜的口径不变。 */

/* name 上屏（顶栏、分类页、词条标签），hint 是分类页的一句说明。 */
static const slang_cat_info_t CATS[SLANG_CAT_COUNT] = {
    [SLANG_CAT_EMOTION] = {"情绪", "心情与反应"},
    [SLANG_CAT_PHRASE] = {"口头禅", "张口就来的话"},
    [SLANG_CAT_PEOPLE] = {"人群", "这类人叫什么"},
    [SLANG_CAT_WORK] = {"职场", "上班这点事"},
    [SLANG_CAT_CODE] = {"AI", "AI与程序员"},
    [SLANG_CAT_LIFE] = {"生活", "花钱与日常"},
    [SLANG_CAT_SURF] = {"冲浪", "网上那些事"},
    [SLANG_CAT_FANDOM] = {"饭圈", "追星用语"},
    [SLANG_CAT_SHIP] = {"嗑CP", "把俩人当一对"},
    [SLANG_CAT_ABBR] = {"缩写", "字母和拼音缩写"},
};

static const slang_entry_t ENTRIES[] = {
    /* 情绪 */
    {"绝绝子", "绝绝子", "jjz", "绝了再加一层", "夸到词穷，也能带点玩笑。", SLANG_CAT_EMOTION},
    {"破防", "破防", "pf", "防线破了", "被一句话或一段内容击中。", SLANG_CAT_EMOTION},
    {"DNA动了", "DNA动了", "dnadl", "基因动了", "被熟悉的东西瞬间抓住。", SLANG_CAT_EMOTION},
    {"上头", "上头", "st", "上头", "越看越停不下来。", SLANG_CAT_EMOTION},
    {"硬控", "硬控", "yk", "看住了", "被内容钉在原地，如硬控三秒。", SLANG_CAT_EMOTION},
    {"下头", "下头", "xt", "下头", "刚才的好感突然掉下去。", SLANG_CAT_EMOTION},
    {"真香", "真香", "zx", "真香", "刚拒绝，转头就接受。", SLANG_CAT_EMOTION},
    {"真的会谢", "真的会谢", "zdhx", "真的会谢", "表面道谢，语气其实在吐槽。", SLANG_CAT_EMOTION},
    {"笑死", "笑死", "xs", "笑死", "觉得很好笑，不是真出事。", SLANG_CAT_EMOTION},
    {"笑不活了", "笑不活了", "xbhl", "笑不活了", "笑到夸张，常当回复。", SLANG_CAT_EMOTION},
    {"蚌埠住了", "蚌埠住了", "bbzl", "绷不住了", "谐音梗，快笑出声或露馅。", SLANG_CAT_EMOTION},
    {"栓Q", "栓Q", "sq", "谢谢", "谢谢的玩笑写法。", SLANG_CAT_EMOTION},
    {"退退退", "退退退", "ttt", "退退退", "想把倒霉事赶开。", SLANG_CAT_EMOTION},
    {"我裂开了", "我裂开了", "wlkl", "我裂开了", "被结果气到或无语。", SLANG_CAT_EMOTION},
    {"我酸了", "我酸了", "wsl", "我酸了", "坦白羡慕。", SLANG_CAT_EMOTION},
    {"我服了", "我服了", "wfl", "我服了", "无语到认输。", SLANG_CAT_EMOTION},
    {"我哭了", "我哭了", "wkl", "我哭了", "被感动，也能是被气笑。", SLANG_CAT_EMOTION},
    {"我直接好了", "我直接好了", "wzjhl", "我直接好了", "听完一段话，心情突然转好。", SLANG_CAT_EMOTION},
    {"我不理解", "我不理解", "wblj", "我不理解", "看不懂对方为什么这样。", SLANG_CAT_EMOTION},
    {"我不服", "我不服", "wbf", "我不服", "结果不认，还想再试。", SLANG_CAT_EMOTION},
    {"我不李姐", "我不李姐", "wblj", "我不理解", "我不理解的谐音玩笑。", SLANG_CAT_EMOTION},
    {"我可以", "我可以", "wky", "心动了", "对初见的人或物心动了。", SLANG_CAT_EMOTION},
    {"我不OK", "我不OK", "wbok", "我不接受", "明确拒绝，语气偏轻。", SLANG_CAT_EMOTION},
    {"芭比Q了", "芭比Q了", "bbql", "完了", "事情砸了，谐音barbecue。", SLANG_CAT_EMOTION},
    {"寄了", "寄了", "jl", "完了", "计划失败，口气很短。", SLANG_CAT_EMOTION},
    {"完了", "完了", "wl", "完了", "预感到要出问题。", SLANG_CAT_EMOTION},
    {"翻车", "翻车", "fc", "翻车", "公开场合没发挥好。", SLANG_CAT_EMOTION},
    {"社死", "社死", "ss", "社会性死亡", "当场尴尬到想消失。", SLANG_CAT_EMOTION},
    {"尴尬癌", "尴尬癌", "gga", "怕尴尬", "一点尴尬就浑身不自在。", SLANG_CAT_EMOTION},
    {"脚趾抠地", "脚趾抠地", "jzkd", "脚趾抠地", "替人尴尬。", SLANG_CAT_EMOTION},
    {"地面坍缩", "地面坍缩", "dmts", "地面坍缩", "尴尬得地面都裂开。", SLANG_CAT_EMOTION},
    {"红温", "红温", "hw", "急红了脸", "脸上挂不住，气到或尬到发烫。", SLANG_CAT_EMOTION},
    {"麻了", "麻了", "ml", "麻了", "无语或震惊到没反应。", SLANG_CAT_EMOTION},
    {"无语", "无语", "wy", "无语", "不知该回什么。", SLANG_CAT_EMOTION},
    {"逆天", "逆天", "nt", "逆天", "离谱到超常，可夸可骂。", SLANG_CAT_EMOTION},
    {"离谱", "离谱", "lp", "离谱", "超出正常预期。", SLANG_CAT_EMOTION},
    {"草", "草", "c", "震惊", "被惊到的一声，常单独发。", SLANG_CAT_EMOTION},
    {"草率了", "草率了", "csl", "草率了", "刚才判断太快。", SLANG_CAT_EMOTION},
    {"好家伙", "好家伙", "hjh", "好家伙", "吃惊，不一定是夸。", SLANG_CAT_EMOTION},
    {"精神状态", "精神状态", "jszt", "精神状态", "调侃状态不稳定。", SLANG_CAT_EMOTION},
    {"发疯文学", "发疯文学", "ffwx", "夸张输出", "用夸张崩溃的话术发泄情绪。", SLANG_CAT_EMOTION},
    {"精神内耗", "精神内耗", "jsnh", "精神内耗", "自己跟自己过不去。", SLANG_CAT_EMOTION},
    {"外耗", "外耗", "wh", "消耗别人", "不内耗自己，让环境分担。", SLANG_CAT_EMOTION},
    {"情绪价值", "情绪价值", "qxjz", "情绪回报", "相处里被接住情绪的获得感。", SLANG_CAT_EMOTION},
    {"爱你老己", "爱你老己", "anlj", "疼过去的自己", "把过去的自己当老朋友来疼。", SLANG_CAT_EMOTION},
    {"敬自己一杯", "敬自己一杯", "jzjyb", "敬自己", "累了一年，先跟自己碰个杯。", SLANG_CAT_EMOTION},
    {"活人感", "活人感", "hrg", "像活人", "发言有温度，不像营销号。", SLANG_CAT_EMOTION},
    {"松弛感", "松弛感", "scg", "不紧绷", "不使劲也有好看的状态。", SLANG_CAT_EMOTION},
    {"看不懂但大为震撼", "看不懂但大为震撼", "kbdddwzh", "看不懂但震撼", "没完全懂，仍然被震住。", SLANG_CAT_EMOTION},
    {"偷感", "偷感", "tg", "偷偷的", "想低调行事，又怕被看穿。", SLANG_CAT_EMOTION},
    {"慕了", "慕了", "ml", "慕了", "羡慕的轻说法。", SLANG_CAT_EMOTION},
    {"泪目", "泪目", "lm", "泪目", "快要被感动哭。", SLANG_CAT_EMOTION},
    {"打脸", "打脸", "dl", "打脸", "后来的事实推翻了原话。", SLANG_CAT_EMOTION},
    {"当场去世", "当场去世", "dcqs", "当场去世", "夸张地说自己受不了。", SLANG_CAT_EMOTION},
    {"我没了", "我没了", "wml", "我没了", "被可爱或好笑的东西击中。", SLANG_CAT_EMOTION},
    {"emo", "情绪低落", "emo", "情绪低落", "说不上来的丧，谁也不想理。", SLANG_CAT_EMOTION},
    {"赢麻了", "赢麻了", "yml", "赢到麻木", "赢得太多，连高兴都麻了。", SLANG_CAT_EMOTION},
    {"炸裂", "炸裂", "zl", "强烈到离谱", "表现或效果猛得不像话。", SLANG_CAT_EMOTION},
    {"爱了爱了", "爱了爱了", "alal", "喜欢上了", "连说两遍的喜欢，很直接。", SLANG_CAT_EMOTION},
    {"爷青回", "爷的青春回来了", "yqh", "青春回来了", "熟悉的老内容回来时的感慨。", SLANG_CAT_EMOTION},
    {"意难平", "意难平", "ynp", "放不下", "对结局耿耿于怀，放不下。", SLANG_CAT_EMOTION},
    {"难绷", "难绷", "nb", "快绷不住", "太离谱或太好笑，快绷不住。", SLANG_CAT_EMOTION},
    {"背手负鼠", "背手负鼠", "bsfs", "累到硬撑", "负鼠表情包：累麻了还得站着。", SLANG_CAT_EMOTION},
    {"夯爆了", "夯爆了", "hbl", "好到极致", "相当于「太棒了」，弹幕里常见。", SLANG_CAT_EMOTION},
    {"中国人能飞", "中国人能飞", "zgrnf", "太自豪了", "随一段说唱走红，表达赞叹或自豪。", SLANG_CAT_EMOTION},
    {"大结果", "大结果", "djg", "小事也算赢", "玩梗把准点下班也叫拿到大结果。", SLANG_CAT_EMOTION},
    {"中式DNA觉醒", "中式DNA觉醒", "zsdnajx", "突然爱上中式", "以前嫌土的中式东西，突然真香。", SLANG_CAT_EMOTION},
    {"哭哭马", "哭哭马", "kkm", "委屈脸小马", "嘴角缝成下撇的委屈脸马年公仔。", SLANG_CAT_EMOTION},

    /* 口头禅 */
    {"来都来了", "来都来了", "ldll", "既来之", "万能理由：都到了，就体验吧。", SLANG_CAT_PHRASE},
    {"这是可以的", "这是可以的", "zskyd", "这是可以的", "认可，语气偏淡。", SLANG_CAT_PHRASE},
    {"也不是不行", "也不是不行", "ybsbx", "也不是不行", "勉强接受。", SLANG_CAT_PHRASE},
    {"那咋了", "那咋了", "nzl", "又怎样", "一句把追问顶回去。", SLANG_CAT_PHRASE},
    {"如何呢又能怎", "如何呢又能怎", "rhnynz", "无所谓", "能怎么样呢，不纠结。", SLANG_CAT_PHRASE},
    {"有一说一", "有一说一", "yysy", "有一说一", "准备说句相对老实的话。", SLANG_CAT_PHRASE},
    {"不是吧", "不是吧", "bsb", "不是吧", "不愿相信刚看到的结果。", SLANG_CAT_PHRASE},
    {"不是哥们", "不是哥们", "bsgm", "不是哥们", "对熟人突然做出的事表示震惊。", SLANG_CAT_PHRASE},
    {"你人还怪好的", "你人还怪好的", "nrhghd", "你人还怪好的", "带笑夸一句，常接在互助后。", SLANG_CAT_PHRASE},
    {"格局打开", "格局打开", "gjdk", "格局打开", "叫人别只盯眼前得失。", SLANG_CAT_PHRASE},
    {"格局小了", "格局小了", "gjxl", "格局小了", "觉得对方想得太窄。", SLANG_CAT_PHRASE},
    {"版本答案", "版本答案", "bbda", "版本答案", "当前最有效的做法。", SLANG_CAT_PHRASE},
    {"遥遥领先", "遥遥领先", "yylx", "领先很多", "差距大到只能这么说。", SLANG_CAT_PHRASE},
    {"最优解", "最优解", "zyj", "最优解", "眼下看起来最好的选择。", SLANG_CAT_PHRASE},
    {"正确的", "正确的", "zqd", "正确的", "表示认可这套做法。", SLANG_CAT_PHRASE},
    {"有点东西", "有点东西", "yddx", "有点东西", "认可对方有两下。", SLANG_CAT_PHRASE},
    {"会说话", "会说话", "hsh", "会说话", "夸这句说得体面。", SLANG_CAT_PHRASE},
    {"会来事", "会来事", "hls", "会来事", "懂得把场面处理圆。", SLANG_CAT_PHRASE},
    {"太会了", "太会了", "thl", "太会了", "觉得对方很懂怎么做。", SLANG_CAT_PHRASE},
    {"包的", "包的", "bd", "包准", "打包票的口气：一定行。", SLANG_CAT_PHRASE},
    {"主打一个", "主打一个", "zdyg", "主打一个", "后面接这件事最突出的特点。", SLANG_CAT_PHRASE},
    {"拿捏", "拿捏", "nn", "拿捏", "掌握得很稳。", SLANG_CAT_PHRASE},
    {"被拿捏", "被拿捏", "bnn", "被拿捏", "自己的反应都被对方料到。", SLANG_CAT_PHRASE},
    {"已老实求放过", "已老实求放过", "ylsqfg", "已老实求放过", "被整蛊或被教育之后认输。", SLANG_CAT_PHRASE},
    {"放过我", "放过我", "fgw", "放过我", "求对方别再继续。", SLANG_CAT_PHRASE},
    {"天花板", "天花板", "thb", "顶级水平", "某个领域最高水平的那一个。", SLANG_CAT_PHRASE},
    {"菜就多练", "菜就多练", "cjdl", "技不如人", "技术不行就回去练，别找借口。", SLANG_CAT_PHRASE},
    {"就这", "就这", "jz", "不过如此", "觉得对方拿出来的不过如此。", SLANG_CAT_PHRASE},
    {"不讲武德", "不讲武德", "bjwd", "不守规矩", "说对方来阴的，带着玩笑口气。", SLANG_CAT_PHRASE},
    {"降维打击", "降维打击", "jwdj", "实力碾压", "用高一个层次的实力去碾压。", SLANG_CAT_PHRASE},
    {"质疑理解成为", "质疑理解成为", "zyljcw", "走完三步", "先质疑，再理解，最后自己成为。", SLANG_CAT_PHRASE},
    {"我要验牌", "我要验牌", "wyyp", "拿证据来", "不信时要求查证的调侃。", SLANG_CAT_PHRASE},
    {"做完你的做你的", "做完你的做你的", "zwndznd", "一个个来", "人太多忙不过来，就挨个稳住。", SLANG_CAT_PHRASE},
    {"我的身材很曼妙", "我的身材很曼妙", "wdschmm", "万能答复", "不想答的问题，就用这句挡回去。", SLANG_CAT_PHRASE},
    {"不讲不讲", "不讲不讲", "bjbj", "不想多说", "万能挡话：问什么都是不讲不讲。", SLANG_CAT_PHRASE},
    {"助我破鼎", "助我破鼎", "zwpd", "给自己打气", "借哪吒的台词，给自己鼓一把劲。", SLANG_CAT_PHRASE},
    {"友好型", "××友好型", "yhx", "专门替你着想", "接在名词后，表示对某类人贴心。", SLANG_CAT_PHRASE},

    /* 人群 */
    {"显眼包", "显眼包", "xyb", "出风头", "存在感过强，但讨人喜欢。", SLANG_CAT_PEOPLE},
    {"小孩哥", "小孩哥", "xhg", "很强的小孩", "年纪小本事大，让人服气。", SLANG_CAT_PEOPLE},
    {"小孩姐", "小孩姐", "xhj", "很强的小孩", "年纪小本事大的女孩子。", SLANG_CAT_PEOPLE},
    {"老登", "老登", "ld", "老家伙", "对中老年男性的轻蔑叫法。", SLANG_CAT_PEOPLE},
    {"卷王", "卷王", "jw", "卷王", "最能加码的那个人。", SLANG_CAT_PEOPLE},
    {"打工人", "打工人", "dgr", "打工人", "自嘲靠上班过活。", SLANG_CAT_PEOPLE},
    {"牛马", "牛马", "nm", "打工自嘲", "像牲口一样被使唤的自称。", SLANG_CAT_PEOPLE},
    {"恋爱脑", "恋爱脑", "lan", "恋爱脑", "遇事先从感情角度想。", SLANG_CAT_PEOPLE},
    {"事业脑", "事业脑", "syn", "事业脑", "遇事先想工作和成果。", SLANG_CAT_PEOPLE},
    {"i人", "i人", "ir", "内向", "MBTI语境里的内向那侧。", SLANG_CAT_PEOPLE},
    {"e人", "e人", "er", "外向", "MBTI语境里的外向那侧。", SLANG_CAT_PEOPLE},
    {"淡人", "淡人", "dr", "情绪淡", "反应平平，喜怒都不浓。", SLANG_CAT_PEOPLE},
    {"浓人", "浓人", "nr", "情绪浓", "喜怒哀乐全写在脸上。", SLANG_CAT_PEOPLE},
    {"选择困难", "选择困难", "xzkn", "选择困难", "几个选项都能耗很久。", SLANG_CAT_PEOPLE},
    {"柠檬精", "柠檬精", "nmj", "柠檬精", "很酸，也就是很羡慕。", SLANG_CAT_PEOPLE},
    {"嘴替", "嘴替", "zt", "代言人", "把我想说的话说出来了。", SLANG_CAT_PEOPLE},
    {"社恐", "社交恐惧", "sk", "怕社交", "一到人多的场合就想跑。", SLANG_CAT_PEOPLE},
    {"社牛", "社交牛人", "sn", "特别外向", "到哪儿都能聊起来，毫不怯场。", SLANG_CAT_PEOPLE},
    {"杠精", "杠精", "gj", "爱抬杠", "专门抬杠，为反对而反对。", SLANG_CAT_PEOPLE},
    {"键盘侠", "键盘侠", "jpx", "网上侠客", "只在网上仗义执言，线下不见。", SLANG_CAT_PEOPLE},
    {"大佬", "大佬", "dl", "高手", "对很厉害的人的称呼，半句恭维。", SLANG_CAT_PEOPLE},
    {"社畜", "社畜", "sc", "上班苦命人", "自嘲是给公司干活的牲口。", SLANG_CAT_PEOPLE},
    {"吗喽", "吗喽", "ml", "广西话的猴子", "拿猴子自比，说打工又累又卑微。", SLANG_CAT_PEOPLE},
    {"普信", "普通却自信", "px", "普通却自信", "条件普通，却格外有自信。", SLANG_CAT_PEOPLE},
    {"爹味", "爹味", "dw", "说教气", "喜欢居高临下地说教。", SLANG_CAT_PEOPLE},
    {"低山臭水", "低山臭水遇知音", "dscs", "抽象知音", "各有短板，却格外合拍的人。", SLANG_CAT_PEOPLE},

    /* 职场 */
    {"CPU我", "CPU我", "cpuw", "拿我运算", "觉得被拿来分析或操控。", SLANG_CAT_WORK},
    {"PUA", "PUA", "pua", "打压再抬", "先贬低再给一点点肯定。", SLANG_CAT_WORK},
    {"画饼", "画饼", "hb", "画饼", "承诺很大，兑现未知。", SLANG_CAT_WORK},
    {"甩锅", "甩锅", "sg", "甩锅", "把责任推给别人。", SLANG_CAT_WORK},
    {"背锅", "背锅", "bg", "背锅", "替别人承担后果。", SLANG_CAT_WORK},
    {"内卷", "内卷", "nj", "内卷", "大家都加码，收益却没增加。", SLANG_CAT_WORK},
    {"躺平", "躺平", "tp", "躺平", "不再跟着卷。", SLANG_CAT_WORK},
    {"摆烂", "摆烂", "bl", "摆烂", "已知要差，索性不补。", SLANG_CAT_WORK},
    {"邪修", "邪修", "xx", "野路子", "不按正路，却偏偏管用。", SLANG_CAT_WORK},
    {"摸鱼", "摸鱼", "my", "摸鱼", "上班或上课时偷偷休息。", SLANG_CAT_WORK},
    {"班味", "班味", "bw", "班味", "长期上班留下的疲惫感。", SLANG_CAT_WORK},
    {"搬砖", "搬砖", "bz", "赚辛苦钱", "把上班说成搬砖，自嘲辛苦。", SLANG_CAT_WORK},
    {"九九六", "996", "jjl", "早9晚9周六", "早9晚9、一周6天的加班制。", SLANG_CAT_WORK},
    {"福报", "福报", "fb", "加班是福报", "调侃把加班说成一种福气。", SLANG_CAT_WORK},
    {"毕业", "毕业", "by", "被裁员", "职场里是裁员的委婉说法。", SLANG_CAT_WORK},
    {"整顿职场", "整顿职场", "zdzc", "治一治公司", "新人敢把职场的规矩掰回来。", SLANG_CAT_WORK},
    {"草台班子", "草台班子", "ctbz", "不专业的团队", "说世界不过是个凑合的班子。", SLANG_CAT_WORK},
    {"降本增效", "降本增效", "jbzx", "花得更少", "黑话：减少开支，往往先从人减起。", SLANG_CAT_WORK},
    {"赋能", "赋能", "fn", "给你加持", "黑话：给人工具和资源。", SLANG_CAT_WORK},
    {"抓手", "抓手", "zs", "切入点", "黑话：把这件事当入手点。", SLANG_CAT_WORK},
    {"闭环", "闭环", "bh", "有始有终", "黑话：事情能自己转完一圈。", SLANG_CAT_WORK},
    {"底层逻辑", "底层逻辑", "dclj", "根本原因", "黑话：说穿了就是基本道理。", SLANG_CAT_WORK},
    {"青梅牛马", "职场发小", "qmnm", "职场竹马", "第一份工作里一起当牛马的同事。", SLANG_CAT_WORK},
    {"精神离职", "精神离职", "jslz", "人在心不在", "人在工位，心已经下班了。", SLANG_CAT_WORK},
    {"一人公司", "一人公司", "yrgs", "一个人加AI", "靠AI和自动化工具，一人开公司。", SLANG_CAT_WORK},
    {"卡急马", "卡急马", "kjm", "到点就想跑", "卡点下班又怕加班的打工人。", SLANG_CAT_WORK},

    /* AI */
    {"删库跑路", "删库跑路", "skpl", "报复性删数据", "干不下去了，删掉数据库走人。", SLANG_CAT_CODE},
    {"祖传代码", "祖传代码", "zcdm", "没人敢动", "很老又没人看懂，谁也不敢改。", SLANG_CAT_CODE},
    {"屎山", "屎山", "ss", "难维护的代码", "越堆越乱的一坨烂代码。", SLANG_CAT_CODE},
    {"重启试试", "重启试试", "cqss", "先重启再说", "IT的万能第一步。", SLANG_CAT_CODE},
    {"提工单", "提工单", "tgd", "正式报修", "报修或报错走流程，先排上队。", SLANG_CAT_CODE},
    {"CV工程师", "复制粘贴工程师", "cvgcs", "复制粘贴", "靠复制粘贴干活的程序员。", SLANG_CAT_CODE},
    {"需求很简单", "需求很简单", "xqhjd", "说起来容易", "产品说很简单，做起来要命。", SLANG_CAT_CODE},
    {"提示词", "提示词", "tsc", "给AI的指令", "写给AI的那句话，写好才管用。", SLANG_CAT_CODE},
    {"降智", "降智", "jz", "变笨了", "说模型或人突然不如从前聪明。", SLANG_CAT_CODE},
    {"幻觉", "幻觉", "hj", "一本正经胡说", "AI编得像真的，其实全是假的。", SLANG_CAT_CODE},
    {"养龙虾", "调教AI智能体", "ylx", "养龙虾", "部署调教开源AI智能体的戏称。", SLANG_CAT_CODE},
    {"手搓", "手搓", "ss", "自己动手做", "能一键生成，偏要一步步自己做。", SLANG_CAT_CODE},
    {"数字员工", "数字员工", "szyg", "AI同事", "接替人整理资料、做报表的软件。", SLANG_CAT_CODE},
    {"词元", "词元", "cy", "AI计量单位", "大模型处理文字的最小单位。", SLANG_CAT_CODE},

    /* 生活 */
    {"搭子", "搭子", "dz", "临时同伴", "为某件事结伴，不谈深交。", SLANG_CAT_LIFE},
    {"干饭人", "干饭人", "gfr", "干饭人", "把吃饭当成一件正经事。", SLANG_CAT_LIFE},
    {"尾款人", "尾款人", "wkr", "尾款人", "还在还预售或分期的人。", SLANG_CAT_LIFE},
    {"疯狂星期四", "疯狂星期四", "fkxqs", "肯德基梗", "每周四的玩梗文案大赛。", SLANG_CAT_LIFE},
    {"V我50", "V我50", "vw50", "借我50", "疯狂星期四文案的结尾杀。", SLANG_CAT_LIFE},
    {"电子榨菜", "电子榨菜", "dzzc", "下饭内容", "吃饭时放来看的轻松内容。", SLANG_CAT_LIFE},
    {"下饭", "下饭", "xf", "下饭", "看着不费劲，适合配饭。", SLANG_CAT_LIFE},
    {"电子宠物", "电子宠物", "dzcw", "电子宠物", "屏幕里的陪伴，不是真动物。", SLANG_CAT_LIFE},
    {"信息差", "信息差", "xxc", "信息差", "有人知道，有人还不知道。", SLANG_CAT_LIFE},
    {"滤镜", "滤镜", "lj", "滤镜", "修图特效，也指看人自带美化。", SLANG_CAT_LIFE},
    {"种草", "种草", "zc", "被安利想买", "看了别人的分享，自己也想要。", SLANG_CAT_LIFE},
    {"拔草", "拔草", "bc", "不想要了", "长草的东西买到了，或不想买了。", SLANG_CAT_LIFE},
    {"安利", "安利", "al", "强烈推荐", "热情地向别人推荐喜欢的东西。", SLANG_CAT_LIFE},
    {"薅羊毛", "薅羊毛", "hym", "捡便宜", "到处凑优惠，能省一点是一点。", SLANG_CAT_LIFE},
    {"吃土", "吃土", "ct", "穷到极点", "花超了，玩笑说穷得只能吃土。", SLANG_CAT_LIFE},
    {"搞钱", "搞钱", "gq", "赚钱", "把赚钱叫得又直接又带劲。", SLANG_CAT_LIFE},
    {"平替", "平价替代", "pt", "平价替代", "更便宜的替代品，效果差不多。", SLANG_CAT_LIFE},
    {"智商税", "智商税", "zss", "冤枉钱", "为没用的东西花的冤枉钱。", SLANG_CAT_LIFE},
    {"避雷", "避雷", "bl", "千万别碰", "提醒别人：这个地方有坑。", SLANG_CAT_LIFE},
    {"村咖", "村里的咖啡馆", "ck", "村里的咖啡馆", "开在乡村里的小咖啡馆。", SLANG_CAT_LIFE},
    {"素颜巴黎", "素颜巴黎", "sybl", "没滤镜的真实", "无滤镜的真实，多指旅行照。", SLANG_CAT_LIFE},
    {"不烧心", "不烧心", "bsx", "靠谱不踩雷", "形容一次体验让人放心、省心。", SLANG_CAT_LIFE},

    /* 冲浪 */
    {"抽象", "抽象", "cx", "抽象", "怪、乱，但又有点好笑。", SLANG_CAT_SURF},
    {"整活", "整活", "zh", "整活", "故意做一段有节目效果的事。", SLANG_CAT_SURF},
    {"搞抽象", "搞抽象", "gcx", "玩抽象", "正事不正经干，专走怪路。", SLANG_CAT_SURF},
    {"搞事", "搞事", "gs", "搞事", "主动挑起一点热闹。", SLANG_CAT_SURF},
    {"整挺好", "整挺好", "zth", "整挺好", "看着乱七八糟，结果居然不错。", SLANG_CAT_SURF},
    {"确实", "确实", "qs", "确实", "表示同意，也可单独回复。", SLANG_CAT_SURF},
    {"好活", "好活", "hh", "好活", "这段表现有意思。", SLANG_CAT_SURF},
    {"典", "典", "d", "很典型", "这反应太常见了。", SLANG_CAT_SURF},
    {"孝", "孝", "x", "好孝顺", "调侃很听某人的话。", SLANG_CAT_SURF},
    {"乐", "乐", "l", "好笑", "觉得有趣，也可以是幸灾乐祸。", SLANG_CAT_SURF},
    {"急了", "急了", "jl", "急了", "对方开始沉不住气。", SLANG_CAT_SURF},
    {"听劝", "听劝", "tq", "听建议", "发出来，就是等大家来改造。", SLANG_CAT_SURF},
    {"省流", "省流", "sl", "省流", "直接给结论，不用看全文。", SLANG_CAT_SURF},
    {"划重点", "划重点", "hzd", "划重点", "提醒只看这一句。", SLANG_CAT_SURF},
    {"课代表", "课代表", "kdb", "总结者", "评论区帮忙划重点的人。", SLANG_CAT_SURF},
    {"先说结论", "先说结论", "xsjl", "先说结论", "把结果放在最前面。", SLANG_CAT_SURF},
    {"已读不回", "已读不回", "ydbh", "已读不回", "看了消息，却不回复。", SLANG_CAT_SURF},
    {"已读乱回", "已读乱回", "ydlh", "已读乱回", "回了，但没接上话题。", SLANG_CAT_SURF},
    {"空耳", "空耳", "ke", "空耳", "按听到的音乱写成另几个字。", SLANG_CAT_SURF},
    {"玩梗", "玩梗", "wg", "玩梗", "把一句现成说法拿来用。", SLANG_CAT_SURF},
    {"接梗", "接梗", "jg", "接梗", "顺着别人的玩笑往下说。", SLANG_CAT_SURF},
    {"烂梗", "烂梗", "lg", "烂梗", "用太多次，已经不好笑。", SLANG_CAT_SURF},
    {"冷梗", "冷梗", "lg", "冷梗", "知道的人不多，现场容易冷掉。", SLANG_CAT_SURF},
    {"名场面", "名场面", "mcm", "名场面", "会被反复提起的一段。", SLANG_CAT_SURF},
    {"高光", "高光", "gg", "高光", "表现最好的那一下。", SLANG_CAT_SURF},
    {"翻红", "翻红", "fh", "翻红", "旧内容又被人拿出来。", SLANG_CAT_SURF},
    {"过气", "过气", "gq", "过气", "以前很火，现在少人提。", SLANG_CAT_SURF},
    {"长尾", "长尾", "cw", "长尾", "热度过后仍有人记得。", SLANG_CAT_SURF},
    {"出圈", "出圈", "cq", "出圈", "从小圈子传到更多人那里。", SLANG_CAT_SURF},
    {"哈基米", "哈基米", "hjm", "猫的昵称", "对猫和可爱事物的爱称。", SLANG_CAT_SURF},
    {"赛博", "赛博", "sb", "赛博", "强调这件事发生在网上。", SLANG_CAT_SURF},
    {"网上冲浪", "网上冲浪", "wscl", "网上冲浪", "随便浏览各处内容。", SLANG_CAT_SURF},
    {"预制朋友圈", "预制朋友圈", "yzpyq", "提前摆拍", "一次拍够，慢慢发成日常。", SLANG_CAT_SURF},
    {"实锤", "实锤", "sc", "实锤", "证据已经比较硬。", SLANG_CAT_SURF},
    {"让子弹飞一会儿", "让子弹飞一会儿", "rzdfyhe", "先等等", "让事态再走两步，别急着下结论。", SLANG_CAT_SURF},
    {"瓜", "瓜", "g", "瓜", "正在传的新鲜事。", SLANG_CAT_SURF},
    {"吃瓜", "吃瓜", "cg", "吃瓜", "围观，先不站队。", SLANG_CAT_SURF},
    {"瓜田", "瓜田", "gt", "瓜田", "消息集中出现的地方。", SLANG_CAT_SURF},
    {"前端时间", "前端时间", "qdsj", "前段时间", "谐音错写，常被当玩笑留下。", SLANG_CAT_SURF},
    {"凡尔赛", "凡尔赛", "fes", "低调炫耀", "用抱怨的壳，装炫耀的核。", SLANG_CAT_SURF},
    {"立flag", "立flag", "lflag", "立下预言", "说了一句很容易被打脸的话。", SLANG_CAT_SURF},
    {"在吗", "在吗", "zm", "你在吗", "一句开场白，看到的人心里一紧。", SLANG_CAT_SURF},
    {"带节奏", "带节奏", "djz", "引导舆论", "故意带偏话题，煽动大家的情绪。", SLANG_CAT_SURF},
    {"反转", "反转", "fz", "剧情倒转", "新消息一出，真相和之前传的相反。", SLANG_CAT_SURF},
    {"营销号", "营销号", "yxh", "流量号", "为了流量什么都敢编的账号。", SLANG_CAT_SURF},
    {"标题党", "标题党", "btd", "骗点击", "标题写得很炸，点开很失望。", SLANG_CAT_SURF},
    {"狗头保命", "狗头保命", "gtbm", "开玩笑的", "发完反话补一个，表示别当真。", SLANG_CAT_SURF},
    {"老六", "老六", "ll", "偷袭的人", "躲在暗处偷袭的玩家，也泛指阴人。", SLANG_CAT_SURF},
    {"人机", "人机", "rj", "像机器人", "骂操作僵硬，分不清是人是机。", SLANG_CAT_SURF},
    {"潜水", "潜水", "qs", "只看不说", "在群里只看消息，从来不出声。", SLANG_CAT_SURF},
    {"白嫖", "白嫖", "bp", "不花钱享受", "不付费也要看，看完还想催更。", SLANG_CAT_SURF},
    {"欧皇", "欧皇", "oh", "运气极好", "抽卡总能抽中，运气好到离谱。", SLANG_CAT_SURF},
    {"非酋", "非酋", "fq", "运气极差", "抽卡总不中，跟欧皇相反。", SLANG_CAT_SURF},
    {"赛博对账", "赛博对账", "sbdz", "互晒生活账", "中美网友互晒账本，比生活成本。", SLANG_CAT_SURF},
    {"China+", "China+", "china", "老外聊中国", "海外China打头的话题。", SLANG_CAT_SURF},
    {"新大众文艺", "新大众文艺", "xdzwy", "人人都能创作", "普通人上网创作并分享的作品。", SLANG_CAT_SURF},
    {"短剧", "短剧", "dj", "几分钟一集", "单集很短、上网就能看的影视剧。", SLANG_CAT_SURF},
    {"雪山救狐狸", "雪山救狐狸", "xsjhl", "AI武侠短剧", "一部AI生成的邵氏风武侠短片。", SLANG_CAT_SURF},

    /* 饭圈 */
    {"入坑", "入坑", "rk", "入坑", "开始认真喜欢一件事。", SLANG_CAT_FANDOM},
    {"谷子", "谷子", "gz", "周边", "谐音goods，收藏类周边。", SLANG_CAT_FANDOM},
    {"退坑", "退坑", "tk", "退坑", "不再追这件事。", SLANG_CAT_FANDOM},
    {"粉了", "粉了", "fl", "粉了", "开始喜欢。", SLANG_CAT_FANDOM},
    {"路人", "路人", "lr", "路人", "不站队，只是看见了。", SLANG_CAT_FANDOM},
    {"黑粉", "黑粉", "hf", "黑粉", "持续关注，但主要是批评。", SLANG_CAT_FANDOM},
    {"唯粉", "唯粉", "wf", "唯粉", "只支持其中一个人。", SLANG_CAT_FANDOM},
    {"团粉", "团粉", "tf", "团粉", "支持整个组合。", SLANG_CAT_FANDOM},
    {"素颜", "素颜", "sy", "素颜", "没怎么修饰的样子。", SLANG_CAT_FANDOM},
    {"营业", "营业", "yy", "营业", "按粉丝期待出现或更新。", SLANG_CAT_FANDOM},
    {"放假", "放假", "fj", "放假", "在粉丝语境里也可指暂时不更新。", SLANG_CAT_FANDOM},
    {"塌房", "塌房", "tf", "塌房", "喜欢的人突然爆出严重问题。", SLANG_CAT_FANDOM},
    {"洗白", "洗白", "xb", "洗白", "试图把不好的事说过去。", SLANG_CAT_FANDOM},
    {"澄清", "澄清", "cq", "澄清", "出来说明某个传闻不实。", SLANG_CAT_FANDOM},
    {"官宣", "官宣", "gx", "官宣", "由本人或机构正式公布。", SLANG_CAT_FANDOM},
    {"暗宣", "暗宣", "ax", "暗宣", "没直说，但放了足够的暗示。", SLANG_CAT_FANDOM},
    {"人设", "人设", "rs", "人设", "对外维持的形象。", SLANG_CAT_FANDOM},
    {"崩人设", "崩人设", "brs", "崩人设", "表现和原有形象对不上。", SLANG_CAT_FANDOM},
    {"应援", "应援", "yy", "粉丝支持", "粉丝为偶像公开捧场、花钱出力。", SLANG_CAT_FANDOM},
    {"拉踩", "拉踩", "lc", "踩一捧一", "抬高一个，顺带贬低另一个。", SLANG_CAT_FANDOM},

    /* 嗑CP */
    {"刀了", "刀了", "dl", "刀了", "被剧情伤到，也指虐心片段。", SLANG_CAT_SHIP},
    {"发糖", "发糖", "ft", "发糖", "给一段让人高兴的互动。", SLANG_CAT_SHIP},
    {"嗑到了", "嗑到了", "kdl", "嗑到了", "从互动里看出了感情线。", SLANG_CAT_SHIP},
    {"嗑CP", "嗑CP", "kcp", "喜欢一对组合", "把两个人的互动当一对来看。", SLANG_CAT_SHIP},
    {"拉郎", "拉郎", "ll", "拉郎", "把原本不配对的人凑成一对。", SLANG_CAT_SHIP},
    {"产品", "产品", "cp", "一对组合", "这里多指CP，不是商品。", SLANG_CAT_SHIP},
    {"营业式发糖", "营业式发糖", "yysft", "营业式发糖", "像完成任务一样放出互动。", SLANG_CAT_SHIP},
    {"锁死", "锁死", "ss", "认定这对", "嗑CP时认准这一对，不改了。", SLANG_CAT_SHIP},

    /* 缩写 */
    {"YYDS", "永远的神", "yyds", "永远的神", "把喜欢的人或东西抬到顶。", SLANG_CAT_ABBR},
    {"xswl", "笑死我了", "xswl", "笑死我了", "笑死我了的拼音缩写，聊天常用。", SLANG_CAT_ABBR},
    {"awsl", "啊我死了", "awsl", "啊我死了", "被萌到或被帅到时的惊呼。", SLANG_CAT_ABBR},
    {"u1s1", "有一说一", "u1s1", "有一说一", "有一说一，只是换成了键盘缩写。", SLANG_CAT_ABBR},
    {"dbq", "对不起", "dbq", "对不起", "对不起的拼音缩写，认错时随手打。", SLANG_CAT_ABBR},
    {"zqsg", "真情实感", "zqsg", "真情实感", "真情实感，追剧嗑CP时常用。", SLANG_CAT_ABBR},
    {"nsdd", "你说得对", "nsdd", "你说得对", "你说得对，常用来结束争论。", SLANG_CAT_ABBR},
    {"pyq", "朋友圈", "pyq", "朋友圈", "朋友圈的拼音缩写，比如刷pyq。", SLANG_CAT_ABBR},
    {"kdl", "嗑到了", "kdl", "嗑到了", "嗑到了的拼音缩写，嗑CP时用。", SLANG_CAT_ABBR},
    {"bdjw", "不懂就问", "bdjw", "不懂就问", "不懂就问，提问前先打个招呼。", SLANG_CAT_ABBR},
    {"wsl", "我酸了", "wsl", "我酸了", "我酸了或我死了的拼音缩写。", SLANG_CAT_ABBR},
    {"npy", "男朋友女朋友", "npy", "对象", "男朋友或女朋友的拼音缩写。", SLANG_CAT_ABBR},
};

#define ENTRY_COUNT ((uint16_t)(sizeof(ENTRIES) / sizeof(ENTRIES[0])))

static char lower_ascii(char ch) {
    if (ch >= 'A' && ch <= 'Z') return (char)(ch - 'A' + 'a');
    return ch;
}

static bool contains_ci(const char *text, const char *query) {
    if (!text || !query || !query[0]) return false;
    size_t qlen = strlen(query);
    for (const char *cursor = text; *cursor; ++cursor) {
        size_t i = 0;
        while (query[i] && lower_ascii(cursor[i]) == lower_ascii(query[i])) ++i;
        if (i == qlen) return true;
        /* 中文按字节前进即可：查询已是完整 UTF-8，错位不会假匹配。 */
        if ((unsigned char)*cursor < 0x80u) continue;
    }
    return false;
}

uint16_t slang_count(void) {
    return ENTRY_COUNT;
}

const slang_entry_t *slang_at(uint16_t index) {
    if (index >= ENTRY_COUNT) return NULL;
    return &ENTRIES[index];
}

bool slang_query_ok(const char *query) {
    if (!query) return false;
    size_t len = 0;
    for (const unsigned char *cursor = (const unsigned char *)query; *cursor; ++cursor) {
        if (++len > SLANG_QUERY_MAX) return false;
        if (*cursor < 0x20u || *cursor == 0x7Fu) return false;
    }
    return true;
}

uint16_t slang_search(const char *query, uint16_t *out, uint16_t cap) {
    if (!out || !cap || !slang_query_ok(query) || !query[0]) return 0u;
    uint16_t found = 0u;
    for (uint16_t i = 0; i < ENTRY_COUNT && found < cap; ++i) {
        const slang_entry_t *entry = &ENTRIES[i];
        if (contains_ci(entry->title, query) || contains_ci(entry->pinyin, query) ||
            contains_ci(entry->reading, query) || contains_ci(entry->gloss, query)) {
            out[found++] = i;
        }
    }
    return found;
}

uint16_t slang_by_initial(char letter, uint16_t *out, uint16_t cap) {
    if (!out || !cap) return 0u;
    char key = lower_ascii(letter);
    if (key < 'a' || key > 'z') return 0u;
    uint16_t found = 0u;
    for (uint16_t i = 0; i < ENTRY_COUNT && found < cap; ++i) {
        if (lower_ascii(ENTRIES[i].pinyin[0]) == key) out[found++] = i;
    }
    return found;
}

uint16_t slang_initial_size(char letter) {
    const char key = lower_ascii(letter);
    if (key < 'a' || key > 'z') return 0u;
    uint16_t n = 0u;
    for (uint16_t i = 0; i < ENTRY_COUNT; ++i) {
        if (lower_ascii(ENTRIES[i].pinyin[0]) == key) ++n;
    }
    return n;
}

const slang_cat_info_t *slang_cat_at(uint8_t cat) {
    if (cat >= SLANG_CAT_COUNT) return NULL;
    return &CATS[cat];
}

const char *slang_cat_name(uint8_t cat) {
    const slang_cat_info_t *info = slang_cat_at(cat);
    return info ? info->name : "";
}

/* 返回该分类的词条下标，按词条原顺序。 */
uint16_t slang_by_cat(uint8_t cat, uint16_t *out, uint16_t cap) {
    if (!out || !cap || cat >= SLANG_CAT_COUNT) return 0u;
    uint16_t found = 0u;
    for (uint16_t i = 0; i < ENTRY_COUNT && found < cap; ++i) {
        if (ENTRIES[i].cat == cat) out[found++] = i;
    }
    return found;
}

uint16_t slang_cat_size(uint8_t cat) {
    uint16_t n = 0u;
    for (uint16_t i = 0; i < ENTRY_COUNT; ++i) {
        if (ENTRIES[i].cat == cat) ++n;
    }
    return n;
}

/* 短评只是把词条或读法重复一遍时，卡上不再显示它，只留分类标签。 */
bool slang_short_adds(const slang_entry_t *entry) {
    return entry && entry->short_gloss[0] &&
           strcmp(entry->short_gloss, entry->title) != 0 &&
           strcmp(entry->short_gloss, entry->reading) != 0;
}

const char *slang_meta_text(const slang_entry_t *entry, char *out, size_t cap) {
    if (!entry) return "";
    if (strcmp(entry->reading, entry->title) == 0) return entry->pinyin;
    if (strlen(entry->pinyin) == strlen(entry->title) &&
        contains_ci(entry->title, entry->pinyin)) return entry->reading;
    if (!out || cap < 1u) return "";
    snprintf(out, cap, "%s%s%s", entry->reading, SLANG_T_SEPARATOR, entry->pinyin);
    return out;
}
