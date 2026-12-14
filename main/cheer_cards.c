// cheer_cards.c - praise-card library + shuffled-bag engine. PURE C.
//
// The card texts below are the single source of truth for the CJK font
// subset: tools/gen_cheer_font.mjs collects every unique character of
// CHEER_CARDS[] and generates main/cheer_font.c from exactly that set.
// Voice: specific, deadpan-warm, lightly teasing - no hollow pep talk.
#include <stdbool.h>

#include "cheer_cards.h"

const cheer_card_t CHEER_CARDS[] = {
    // ---- DAILY ----
    { "按时吃了三顿饭，这事你干得不错", CHEER_GRP_DAILY },
    { "今天没对任\n何人发\n火，记一笔", CHEER_GRP_DAILY },
    { "把外卖吃出堂食的认真，是种能力", CHEER_GRP_DAILY },
    { "收拾桌子的样子，像在给明天递台阶", CHEER_GRP_DAILY },
    { "洗完澡才躺\n下的夜晚，\n是加分项", CHEER_GRP_DAILY },
    { "垃圾是今天\n倒的吧，\n我看见了", CHEER_GRP_DAILY },
    { "你走路带\n风，风都\n让了你三次", CHEER_GRP_DAILY },
    { "今天的你，电量比手机耐用", CHEER_GRP_DAILY },
    { "少喝的那杯奶茶，身体悄悄记下了", CHEER_GRP_DAILY },
    { "哼歌跑调，但心情是真的", CHEER_GRP_DAILY },
    { "早起了\n十分钟，\n全天都赚了", CHEER_GRP_DAILY },
    { "今天的黑眼\n圈，是昨晚\n认真的勋章", CHEER_GRP_DAILY },
    { "你挑的水果，就没有不甜的", CHEER_GRP_DAILY },
    { "下雨天带了\n伞，这叫远见", CHEER_GRP_DAILY },
    { "今天笑的次\n数，超出\n平均值了", CHEER_GRP_DAILY },
    { "阳台那盆花，还好有你", CHEER_GRP_DAILY },
    { "杯子里的半\n杯水，明天\n也能喝完", CHEER_GRP_DAILY },
    { "袜子配了对，秩序感回来了", CHEER_GRP_DAILY },
    { "今天没熬夜，身体记住了", CHEER_GRP_DAILY },
    { "便利店关东\n煮，因你\n多卖了串", CHEER_GRP_DAILY },
    { "坐姿端正了\n三分钟，\n腰很感动", CHEER_GRP_DAILY },
    { "泡面里卧了\n个蛋，档次\n不一样了", CHEER_GRP_DAILY },
    { "钥匙一摸\n就在，\n秩序感满分", CHEER_GRP_DAILY },
    { "睡前手机放远了，这波高级", CHEER_GRP_DAILY },
    { "今天的午\n睡，睡出了\n周末的质量", CHEER_GRP_DAILY },
    { "水今天喝够\n了，身体\n悄悄记账", CHEER_GRP_DAILY },
    { "那个黄灯\n没闯，\n命是自己的", CHEER_GRP_DAILY },
    { "洗的衣服全\n干了，天\n气也帮你", CHEER_GRP_DAILY },
    { "快递纸箱压平了再扔，讲究", CHEER_GRP_DAILY },
    { "电梯让人\n先下，\n风度还在", CHEER_GRP_DAILY },
    { "挑的西红柿够红，眼光在线", CHEER_GRP_DAILY },
    // ---- WORK ----
    { "会上没人接的话，你接了", CHEER_GRP_WORK },
    { "周报写得不\n虚，这是\n稀缺品质", CHEER_GRP_WORK },
    { "改到第三版\n还没骂人，\n修养在线", CHEER_GRP_WORK },
    { "那个没人想碰的坑，你填了", CHEER_GRP_WORK },
    { "摸鱼归来还\n能满血，\n这叫弹性", CHEER_GRP_WORK },
    { "回消息像在救火，这叫可靠", CHEER_GRP_WORK },
    { "今天干的活，对得起工资条", CHEER_GRP_WORK },
    { "老板没看见\n的活，我替\n他看见了", CHEER_GRP_WORK },
    { "把烂需求聊成了人话，专业", CHEER_GRP_WORK },
    { "下班的瞬间，你比谁都体面", CHEER_GRP_WORK },
    { "工位再乱，\n你一秒就\n能找到笔", CHEER_GRP_WORK },
    { "你提的那句\n风险，后\n来应验了", CHEER_GRP_WORK },
    { "会议缩短十\n分钟，有\n你的功劳", CHEER_GRP_WORK },
    { "你没甩锅，锅自己碎了", CHEER_GRP_WORK },
    { "打断你八次\n的人，都被\n你忍住了", CHEER_GRP_WORK },
    { "今天没说\n「随便」，\n决策力在线", CHEER_GRP_WORK },
    { "你删掉的那\n段代码，\n没人敢删", CHEER_GRP_WORK },
    { "需求变了\n三次，你只\n翻了一次白眼", CHEER_GRP_WORK },
    { "准点出现的\n你，比打\n卡机可靠", CHEER_GRP_WORK },
    { "甲方今天没\n发作，是\n你的功劳", CHEER_GRP_WORK },
    { "把截止日期活成了截止日期", CHEER_GRP_WORK },
    { "把甩来的锅，稳稳放了回去", CHEER_GRP_WORK },
    { "拒绝了无效\n会议，时\n间回来了", CHEER_GRP_WORK },
    { "新人问的\n问题，你\n答得耐心", CHEER_GRP_WORK },
    { "文档补全了，后来人会谢你", CHEER_GRP_WORK },
    { "截止日前\n交了，\n还提前半天", CHEER_GRP_WORK },
    { "电话里总结\n的三条，\n全被采纳", CHEER_GRP_WORK },
    { "报表一遍\n就对，\n眼睛值钱", CHEER_GRP_WORK },
    { "帮实习生救\n的那段代\n码，算积德", CHEER_GRP_WORK },
    { "跨部门\n那场架，你\n劝得体面", CHEER_GRP_WORK },
    { "今天没硬撑，也没摆烂，节奏刚好", CHEER_GRP_WORK },
    // ---- STUDY ----
    { "错题本又厚\n了一页，\n是真在学", CHEER_GRP_STUDY },
    { "坐得住冷板\n凳的人，现\n在不多了", CHEER_GRP_STUDY },
    { "那个概念，\n你今天真\n的搞懂了", CHEER_GRP_STUDY },
    { "背了五十个\n词，忘十个，\n净赚四十", CHEER_GRP_STUDY },
    { "你问的问题，老师记住了", CHEER_GRP_STUDY },
    { "慢慢啃，骨头缝里都是营养", CHEER_GRP_STUDY },
    { "今天的笔\n记，未来的\n你会回来抄", CHEER_GRP_STUDY },
    { "卡住的地\n方，恰好\n在分水岭上", CHEER_GRP_STUDY },
    { "图书馆的\n灯，为你多\n亮了一会儿", CHEER_GRP_STUDY },
    { "复习没逃，及格线提前谢你", CHEER_GRP_STUDY },
    { "你划的重点，后来都考了", CHEER_GRP_STUDY },
    { "一页一页来，书又不会跑", CHEER_GRP_STUDY },
    { "关掉短视频\n去背书，这\n操作很顶", CHEER_GRP_STUDY },
    { "今天的专注，够写进简历", CHEER_GRP_STUDY },
    { "同桌刷手机\n的时候，\n你在变强", CHEER_GRP_STUDY },
    { "错一次就会，这是天赋的另一种形态", CHEER_GRP_STUDY },
    { "倍速听懂，\n脑子转得\n比老师快", CHEER_GRP_STUDY },
    { "背单词软件今天先认输了", CHEER_GRP_STUDY },
    { "把「明天\n再说」过成了\n「今天说了」", CHEER_GRP_STUDY },
    { "草稿纸的用\n量，就是思\n考的密度", CHEER_GRP_STUDY },
    { "交卷前检查了名字，稳", CHEER_GRP_STUDY },
    { "第三遍才懂\n的知识\n点，也作数", CHEER_GRP_STUDY },
    { "笔记记得\n少，但句\n句是自己的", CHEER_GRP_STUDY },
    { "睡前那\n一页书，\n真看进去了", CHEER_GRP_STUDY },
    { "错题全标记\n了，下次它\n们死定了", CHEER_GRP_STUDY },
    { "网课没开\n倍速，\n一遍过", CHEER_GRP_STUDY },
    { "打卡一百\n天，手腕\n都认识你了", CHEER_GRP_STUDY },
    { "给同学\n讲懂了，\n这才算真懂", CHEER_GRP_STUDY },
    { "那个问题，你追到了根上", CHEER_GRP_STUDY },
    { "草稿纸正面\n写满，翻\n面接着来", CHEER_GRP_STUDY },
    { "考前没慌，按计划过了一遍", CHEER_GRP_STUDY },
    // ---- BRAVE ----
    { "手心出汗还\n是举了\n手，这叫勇", CHEER_GRP_BRAVE },
    { "没等「准备\n好」，直\n接开始了", CHEER_GRP_BRAVE },
    { "拒绝得干脆，对方反而敬你", CHEER_GRP_BRAVE },
    { "道歉说出口，比赢一场难", CHEER_GRP_BRAVE },
    { "第一次总是笨拙的，你迈了", CHEER_GRP_BRAVE },
    { "把「算了」\n咽回去，又\n试了一次", CHEER_GRP_BRAVE },
    { "紧张着上\n台，比淡定\n上台了不起", CHEER_GRP_BRAVE },
    { "敢说「这个我不懂」，进步开始计时", CHEER_GRP_BRAVE },
    { "一个人吃\n饭，一个人\n扛事，都算", CHEER_GRP_BRAVE },
    { "退出不合适\n的局，是成\n年人的勇", CHEER_GRP_BRAVE },
    { "没跟风，守住了自己的判断", CHEER_GRP_BRAVE },
    { "深夜那条\n消息，\n你发对了", CHEER_GRP_BRAVE },
    { "认输认得\n体面，\n也是赢", CHEER_GRP_BRAVE },
    { "说出真实想\n法，空气\n都干净了", CHEER_GRP_BRAVE },
    { "摔了，骂了一句，站起来了", CHEER_GRP_BRAVE },
    { "那通电话拖\n了三天，\n还是打了", CHEER_GRP_BRAVE },
    { "你替别人说了句公道话", CHEER_GRP_BRAVE },
    { "眼泪擦干的\n速度，比\n想象中快", CHEER_GRP_BRAVE },
    { "敢麻烦别人，是信任的开始", CHEER_GRP_BRAVE },
    { "今天没有逃，日子认了", CHEER_GRP_BRAVE },
    { "重新开始的\n人，手里都\n握着旧地图", CHEER_GRP_BRAVE },
    { "群里那句大实话，是你说的", CHEER_GRP_BRAVE },
    { "体检报告点开看了，勇", CHEER_GRP_BRAVE },
    { "删掉消耗你的人，手起刀落", CHEER_GRP_BRAVE },
    { "第一次进自由重量区，没缩", CHEER_GRP_BRAVE },
    { "请路人帮拍合影，你开的口", CHEER_GRP_BRAVE },
    { "拒绝那个\n电话，\n没编理由", CHEER_GRP_BRAVE },
    { "承认搞砸了，然后修好了", CHEER_GRP_BRAVE },
    { "提加薪的三\n个理由，\n写得漂亮", CHEER_GRP_BRAVE },
    { "独自看完恐怖片，没快进", CHEER_GRP_BRAVE },
    { "对医生的疑\n问，问清\n楚了才走", CHEER_GRP_BRAVE },
    // ---- NIGHT 夜猫子 ----
    { "凌晨一点只剩\n你和电脑醒着", CHEER_GRP_NIGHT },
    { "熬的不是夜，\n是一点没人\n打扰的清净", CHEER_GRP_NIGHT },
    { "夜宵泡得再糊\n也暖了胃和心", CHEER_GRP_NIGHT },
    { "手机又刷到\n两点，屏幕\n也替你困了", CHEER_GRP_NIGHT },
    { "失眠的时候\n连脑子都在\n加班，辛苦", CHEER_GRP_NIGHT },
    { "夜里的灵感\n白天不认账\n也是灵感", CHEER_GRP_NIGHT },
    { "想通了一件事\n这觉睡得值", CHEER_GRP_NIGHT },
    { "晚风没催你\n睡，免费陪\n到这会儿", CHEER_GRP_NIGHT },
    { "台灯陪你熬\n到现在，没\n半句怨言", CHEER_GRP_NIGHT },
    { "又是全世界\n都睡了的\n清静时候", CHEER_GRP_NIGHT },
    { "眼睛酸了就\n闭一会儿，\n卡不着急", CHEER_GRP_NIGHT },
    { "夜是你的，\n黑眼圈也算\n独家配饰", CHEER_GRP_NIGHT },
    { "加班到这个点\n你比报表重要", CHEER_GRP_NIGHT },
    { "外面的路灯\n陪你亮着，\n不止你一个", CHEER_GRP_NIGHT },
    { "凌晨的安静是\n你一个人包场", CHEER_GRP_NIGHT },
    { "睡前定好了\n闹钟，明天\n有人接你", CHEER_GRP_NIGHT },
    { "熬夜的你仍\n记得喝水，\n很可以", CHEER_GRP_NIGHT },
    { "夜色免费，\n你多享受了\n好几个小时", CHEER_GRP_NIGHT },
    { "明早的你也许\n会骂现在的你\n先夸为敬", CHEER_GRP_NIGHT },
    { "世界睡了，\n你还醒着赚\n到了安静", CHEER_GRP_NIGHT },
    // ---- OUT 出门在外 ----
    { "行李箱轮子\n一路响，像\n给你打拍子", CHEER_GRP_OUT },
    { "陌生城市\n都没迷路，\n方向感在线", CHEER_GRP_OUT },
    { "你给人让了\n座，这一站\n你最高", CHEER_GRP_OUT },
    { "充电宝带了\n出门，人生\n稳了一半", CHEER_GRP_OUT },
    { "高铁上啃完\n半本书，这\n趟值了", CHEER_GRP_OUT },
    { "伞在包里，天\n气预报也得\n让你三分", CHEER_GRP_OUT },
    { "问了路，顺\n便把胆量和\n礼貌都练了", CHEER_GRP_OUT },
    { "排队排得心\n平气和，修\n为可以", CHEER_GRP_OUT },
    { "证件钱包都\n在身上，今\n天很靠谱", CHEER_GRP_OUT },
    { "打包了家乡\n的味道，走\n多远都有底", CHEER_GRP_OUT },
    { "车票订得比\n谁都早，从\n不赶时间", CHEER_GRP_OUT },
    { "走了一天还\n抬头看了晚\n霞，好状态", CHEER_GRP_OUT },
    { "陌生的路口\n也敢自己拍\n板，成长了", CHEER_GRP_OUT },
    { "住的地方虽\n小，收拾得\n像个家", CHEER_GRP_OUT },
    { "想家就打了\n电话，你\n做得对", CHEER_GRP_OUT },
    { "出差还带了\n运动鞋，是\n懂生活的", CHEER_GRP_OUT },
    { "在外喝够水\n吃饱饭，把\n自己照顾好", CHEER_GRP_OUT },
    { "落地就报了\n平安，靠\n的是你", CHEER_GRP_OUT },
    { "旅途的囧事\n以后都是段\n子，先存着", CHEER_GRP_OUT },
    { "一个人在外\n也把日子过\n明白了", CHEER_GRP_OUT },
    // ---- CARE 低落 / 生病 ----
    { "药按时吃了，\n这事不酷，\n但靠谱", CHEER_GRP_CARE },
    { "没胃口也吃了\n一口，身体\n收到了", CHEER_GRP_CARE },
    { "没硬撑，把\n休息排进了\n今天的日程", CHEER_GRP_CARE },
    { "推掉了那个\n局，身体记\n你一功", CHEER_GRP_CARE },
    { "哭完了还去\n洗了把脸，\n这叫收尾", CHEER_GRP_CARE },
    { "说了「我不太\n好」，这句\n比什么都难", CHEER_GRP_CARE },
    { "低落的日子\n你也把窗开\n了，风记得", CHEER_GRP_CARE },
    { "今晚十点就\n睡了，这是\n正经的自救", CHEER_GRP_CARE },
    { "没怪自己，\n这比看起来\n难多了", CHEER_GRP_CARE },
    { "碗先泡着，\n人先躺着，\n顺序对了", CHEER_GRP_CARE },
    { "量了体温，\n也喝了水，\n功课没落下", CHEER_GRP_CARE },
    { "号挂上了，\n这一步比想\n的容易一点", CHEER_GRP_CARE },
    { "今天的事只\n做了三件，\n三件都算数", CHEER_GRP_CARE },
    { "换了身干净\n衣服，低落\n也讲体面", CHEER_GRP_CARE },
    { "下楼走了十\n分钟，太阳\n和你都到了", CHEER_GRP_CARE },
    { "开口麻烦了\n别人，只道\n歉了一次", CHEER_GRP_CARE },
    { "放下手机去\n补觉，这笔\n交易很划算", CHEER_GRP_CARE },
    { "今天没好转\n也没关系，\n你还在场呢", CHEER_GRP_CARE },
    { "给自己煮了\n碗热的，没\n糊弄过去", CHEER_GRP_CARE },
    { "难熬的一天\n熬过去了，\n不夸你夸谁", CHEER_GRP_CARE },
    // ---- FIT 运动 / 健身 ----
    { "拉伸了五分\n钟，没糊弄\n自己的腰", CHEER_GRP_FIT },
    { "楼梯爬了，\n电梯今天闲\n了一天", CHEER_GRP_FIT },
    { "最后一组做\n完了，肌肉\n记下了", CHEER_GRP_FIT },
    { "下雨也没偷\n懒，客厅变\n成了操场", CHEER_GRP_FIT },
    { "练前记得热\n身，这叫把\n自己当回事", CHEER_GRP_FIT },
    { "走了一站路\n才上车，这\n站赚到了", CHEER_GRP_FIT },
    { "今天没破纪\n录，但人到\n了，这就行", CHEER_GRP_FIT },
    { "喝水的次数\n终于追上了\n出汗的次数", CHEER_GRP_FIT },
    { "休息日真的\n在休息，没\n偷偷加练", CHEER_GRP_FIT },
    { "运动会流的\n汗，比焦虑\n便宜多了", CHEER_GRP_FIT },
    { "第一天去健\n身房，没在\n门口折返", CHEER_GRP_FIT },
    { "晚饭后走了\n二十分钟，\n夜宵让位了", CHEER_GRP_FIT },
    { "深蹲比昨天\n深了一点，\n膝盖没意见", CHEER_GRP_FIT },
    { "没等「有空\n了」，今天\n就动了", CHEER_GRP_FIT },
    { "体重秤的数\n字没动，但\n你没停", CHEER_GRP_FIT },
    { "为了明天的\n锻炼，今晚\n早点睡了", CHEER_GRP_FIT },
    { "跑步机旁边\n的人在偷看\n你的配速", CHEER_GRP_FIT },
    { "计划了三周\n的第一次，\n今天兑现了", CHEER_GRP_FIT },
    { "平板撑多撑\n了十秒，这\n十秒是真的", CHEER_GRP_FIT },
    { "出了汗，洗\n了澡，今天\n闭环了", CHEER_GRP_FIT },
    // ---- SAY 社交 / 表达 ----
    { "会上你开了\n口，声音没\n抖太多", CHEER_GRP_SAY },
    { "那条躺了三\n天的消息，\n今天回了", CHEER_GRP_SAY },
    { "说了句「不\n去」，没编\n一句理由", CHEER_GRP_SAY },
    { "「谢谢」说\n出了口，没\n只写在心里", CHEER_GRP_SAY },
    { "大家都想问\n的问题，今\n天你问了", CHEER_GRP_SAY },
    { "先道的歉，\n这局你赢得\n最漂亮", CHEER_GRP_SAY },
    { "夸人夸得很\n具体，对方\n笑得很真", CHEER_GRP_SAY },
    { "自我介绍没\n背稿子，居\n然还挺顺", CHEER_GRP_SAY },
    { "把「不行」\n说得心平气\n和，高手", CHEER_GRP_SAY },
    { "拖了半个月\n的电话，你\n今天打了", CHEER_GRP_SAY },
    { "意见不同，\n你也没抬高\n嗓门，稳", CHEER_GRP_SAY },
    { "给老朋友发\n了句「最近\n怎么样」", CHEER_GRP_SAY },
    { "开了摄像头\n参加会议，\n今天很坦荡", CHEER_GRP_SAY },
    { "那个冷场的\n玩笑，你自\n己接住了", CHEER_GRP_SAY },
    { "群里发了言\n没人接，也\n不算尴尬", CHEER_GRP_SAY },
    { "拒绝的理由\n说得体面，\n自己也不亏", CHEER_GRP_SAY },
    { "主动跟不太\n熟的同事打\n了个招呼", CHEER_GRP_SAY },
    { "把想说的写\n了下来，说\n得比想的好", CHEER_GRP_SAY },
    { "今天听了很\n久，一次话\n也没抢", CHEER_GRP_SAY },
    { "汇报只讲了\n重点，全场\n没人看表", CHEER_GRP_SAY },
};

const size_t CHEER_CARD_COUNT = sizeof(CHEER_CARDS) / sizeof(CHEER_CARDS[0]);

// Bag order/pos/count/base are uint8_t: the library can never exceed 255
// cards (CHEER_BAG_MAX pins the ceiling, this pins the invariant).
_Static_assert(CHEER_BAG_MAX <= 255, "bag indices and counts are uint8_t");
_Static_assert(sizeof(CHEER_CARDS) / sizeof(CHEER_CARDS[0]) <= CHEER_BAG_MAX,
               "library must fit the fixed-size bag");

const char *cheer_grp_chip(int grp) {
    static const char *const chips[CHEER_GRP_COUNT] = {
        "DAILY", "WORK", "STUDY", "BRAVE", "NIGHT", "OUT", "CARE", "FIT",
        "SAY",
    };
    if (grp < 0 || grp >= CHEER_GRP_COUNT) return "";
    return chips[grp];
}

// Chip colors, all >= 5:1 on CHEER_CARD_PAPER (WCAG AA small text;
// DAILY darkened from 0xA05A10, which measured 4.8:1).
uint32_t cheer_grp_color(int grp) {
    static const uint32_t colors[CHEER_GRP_COUNT] = {
        0x9B570F, 0x2F6B4F, 0x4A5FA5, 0xB03A3A, 0x53417E, 0x1F6E68,
        0x6B3A5B, 0x3F5A2A, 0x1F5A8C,
    };
    if (grp < 0 || grp >= CHEER_GRP_COUNT) return 0;
    return colors[grp];
}

uint32_t cheer_rng_next(uint32_t *state) {
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x ? x : 0x9E3779B9u;   // never stick at zero
    return *state;
}

static void bag_shuffle(cheer_bag_t *bag, uint32_t seed, uint8_t base,
                        uint8_t count) {
    bag->rng = seed ? seed : 1u;
    bag->count = count;
    bag->base = base;
    bag->pos = 0;
    bag->last = -1;
    for (uint8_t i = 0; i < count; i++) bag->order[i] = i;
    // Fisher-Yates: shuffle the whole deck once.
    for (uint8_t i = count - 1; i > 0; i--) {
        uint32_t r = cheer_rng_next(&bag->rng) % (uint32_t)(i + 1);
        uint8_t t = bag->order[i];
        bag->order[i] = bag->order[r];
        bag->order[r] = t;
    }
    // An all-identity shuffle is statistically possible for tiny decks;
    // with 224 cards it cannot happen, but guard anyway: swap the first two
    // if the bag came out fully sorted (deterministic, test-friendly).
    bool sorted = true;
    for (uint8_t i = 0; i < count; i++) {
        if (bag->order[i] != i) { sorted = false; break; }
    }
    if (sorted && count > 1) {
        bag->order[0] = 1;
        bag->order[1] = 0;
    }
}

void cheer_bag_init(cheer_bag_t *bag, uint32_t seed, uint8_t count) {
    bag_shuffle(bag, seed, 0, count);
}

void cheer_bag_init_window(cheer_bag_t *bag, uint32_t seed, uint8_t base,
                           uint8_t count) {
    bag_shuffle(bag, seed, base, count);
}

void cheer_grp_extent(int grp, int *start, int *count) {
    int s = -1, c = 0;
    for (size_t i = 0; i < CHEER_CARD_COUNT; i++) {
        if (CHEER_CARDS[i].grp == grp) {
            if (s < 0) s = (int)i;
            c++;
        }
    }
    if (start) *start = s < 0 ? 0 : s;
    if (count) *count = c;
}

int cheer_bag_draw(cheer_bag_t *bag) {
    if (bag->count == 0) return -1;
    if (bag->pos >= bag->count) {
        int16_t prev_last = bag->last;
        bag_shuffle(bag, cheer_rng_next(&bag->rng), bag->base, bag->count);
        // no-repeat rule across the reshuffle boundary (absolute indices)
        if ((int)bag->base + bag->order[0] == prev_last && bag->count > 1) {
            bag->order[0] = bag->order[1];
            bag->order[1] = (uint8_t)(prev_last - bag->base);
        }
    }
    int idx = bag->base + bag->order[bag->pos++];
    bag->last = (int16_t)idx;
    return idx;
}

int cheer_stage_of(uint32_t count) {
    static const uint32_t th[CHEER_STAGE_COUNT] = { 0, 10, 30, 80, 160, 320 };
    int s = 0;
    for (int i = 0; i < CHEER_STAGE_COUNT; i++) {
        if (count >= th[i]) s = i;
    }
    return s;
}

uint32_t cheer_stage_floor(int stage) {
    static const uint32_t th[CHEER_STAGE_COUNT] = { 0, 10, 30, 80, 160, 320 };
    if (stage <= 0) return 0;
    if (stage >= CHEER_STAGE_COUNT) stage = CHEER_STAGE_COUNT - 1;
    return th[stage];
}
