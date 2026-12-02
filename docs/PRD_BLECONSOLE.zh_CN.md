<p align="right"><a href="PRD_BLECONSOLE.md">English</a> | 简体中文</p>

# BLE CONSOLE - 蓝牙串口巡检控制台

> 状态：已实现——链路建立、CCCD 订阅与发送已在 BCL60-BLE 真机验证
> （2026-12-02）；通知回显待串口对端验证
> 硬件：FoloToy AI Passport（ESP32-C3、240x320 ST7789P3、三 ADC 按键）；无音频需求
> 目标分支：feature/ble-console（基 origin/main 1c9e8b1）
> PRD 版本：v1.0（2026-11-13 初版：BLE central 巡检控制台——扫描连接 BLE 透传型
> 串口适配器，向交换机/路由器 console 口发送内置运维命令库并滚屏查看回显；
> 可行性结论见 D:\claude\ai-passport-ble-serial-feasibility.md，2026-10-21）
> PRD 更新：2026-11-30/12-01——先列全部服务再匹配（适配器容错）、按 MTU
> 分块发送、OUTPUT 13 行、LINK 状态行显示「SENT <命令>」
> PRD 更新：2026-12-02——描述符发现改从 notify 值句柄读到其特征定义末尾
> （BCL60-BLE 真机验证：`cccd ok 17`）、发现调用返回值逐个检查、页脚新增
> SVC/CHR/DSC TIMEOUT、OUTPUT 长按在链路已断时同样回 SCAN、输出流入时
> 屏幕保持点亮、丢弃的回显块计数、ANSI 剥除状态跨块保持、仅 indicate 的
> 特征写 02 00
> 模式：创作者选定的运维工具 play（方向 B：设备作 central 主控端）

## 1. 产品概述

- AI Passport 变成口袋里的串口巡检终端：BLE 主控端连「BLE 透传型蓝牙转
  RS232/TTL 适配器」（NUS / FFF0（JDY 系）/ FFE0（HM-10 系）/ AE00
  （Telink 系）四类服务自动识别），透传交换机 console 命令。
- 完全离线；不配对不加密 v1（串口适配器均为开放链路）。
- 视觉沿用家族夜航蓝（EAR/OTP 基线）。

## 2. 硬件与协议事实

- ESP32-C3 仅 BLE 无经典蓝牙——SPP 型（HC-05/06）适配器物理不可连，
  采购必须选 BLE 透传型 + RS232 电平款。
- 固件需开 `CONFIG_BT_NIMBLE_ROLE_CENTRAL=y` + `ROLE_OBSERVER=y`
  （基线默认均为 n）；单连接。
- 服务识别：先列全部服务（`ble_gattc_disc_all_svcs`，ATT Read By Group
  Type），再按优先级取命中的候选：NUS
  `6e400001-b5a3-f393-e0a9-e50e24dcca9e` → `FFF0` → `FFE0` → `AE00`。
  不用 Find By Type Value（`disc_svc_by_uuid`）：BCL60-BLE 适配器对它的应答
  会让 NimBLE 报 `SVC ERR` 自断，而 Read By Group Type 正常。特征不写死
  UUID，按属性挑：write = 首个含 WRITE/WRITE_NR 的特征，notify = 首个含
  NOTIFY/INDICATE 的特征（取 notify 值句柄后的第一个 0x2902 CCCD 写 01 00，
  仅支持 indicate 的特征写 02 00；一个都没列出时写值句柄 +1；描述符从
  notify 值句柄之后读到该特征定义的
  最后一个句柄）。每次发现调用的返回值都检查：同步失败不会建立 ATT 过程，
  之后既没有回调也不会触发 NimBLE 的 30s 无应答超时；对端一直不应答的发现
  以页脚 SVC/CHR/DSC TIMEOUT 结束链路。
- 回显字节按 96 字节一条的事件上报。桥接任务把每条事件转进派发队列、
  不丢弃；BLE 队列装不下的块在 host 任务里丢弃并计数，OUTPUT 副行显示
  计数（「N LINES - N LOST」）。
- 扫描窗口还开着时请求重扫会被忽略：不会清空列表却不重开窗口。
- 连接后 `ble_gattc_exchange_mtu`；发送 = 每行尾补 `\r\n`，按不超过
  MTU−3 字节拆成连续 ATT 写（NimBLE 对超长 PDU 静默截断；拆分由
  `cc_cmd_tx_plan` 完成、主机测试覆盖；NimBLE 按连接排队 ATT 请求，分块
  顺序不乱）；宏逐行间隔 300ms。
- 无 RTC / 无 NVS 需求 v1（不记历史）。

## 3. 界面与按键（240x320，Montserrat 14/20，全 ASCII）

| 屏 | 布局（像素预算） | 按键 |
| --- | --- | --- |
| SCAN | 标题 "SCAN" y10(20px)+右上电量；统计行 y36 "N FOUND - SCAN/IDLE/<原因>"（14px，216px 盒，LV_LABEL_LONG_DOT）；设备行 y56+30i h28（pad2，名字 20px LV_LABEL_LONG_DOT 上限 150px、右侧 RSSI 14px），8 行表上的 7 行窗口；胶囊 "OK: LINK   LONG: RESCAN" | UP/DOWN 选；OK 连接；长按 OK 重扫；开机自动扫 8s |
| LINK | 标题=对端名（20px 居中 LONG_DOT 150px，与右上电量留距）；状态行 y36，固定 216x16 盒（14px muted）：首次发送前 "LINK -67dBm MTU 247"，之后 "SENT <命令>"（两者都在 204px 字宽契约预算内）；命令行 y56+33i h30，6 行窗口（左=命令文本 14px ≤21 字符，右=组标签 GEN/HW/CS/MAC，合计 ≤194px 选中行内宽）；胶囊 "OK: SEND   LONG: VIEW" | UP/DOWN 滚列表；OK 发送（宏=逐行）；长按 OK 进 OUTPUT |
| OUTPUT | 标题 "OUTPUT" y10；副行 y36 "%u LINES"（14px；丢过回显块时追加「- %u LOST」）；回显区 x8 y56 w224 h208：13 逻辑行窗口，每行一个 224x16 裁剪单元（14px 行高 16px）；超长行在纯模块内软折行 28 列，仍宽于 224px 的行在右缘截断；胶囊 "OK: CMD   LONG: UNLINK" | UP/DOWN 整窗滚动（DOWN 钳到末窗）；OK 回 LINK；长按 OK 断开回 SCAN |

- 返回规则：每屏恰有一个手势回上级（LINK 长按=进 OUTPUT，OUTPUT 长按=断开
  回 SCAN，链路已断时同样回 SCAN；见胶囊提示）。
- 空扫描态：屏中提示 "NO DEVICES - LONG OK TO SCAN"。
- 电源：SCAN 闲置 10s 调光 30%、60s 深睡（按键唤醒，key_guard 强制接线）；
  SCANNING/LINK/OUTPUT 不睡；LINK/OUTPUT 在 10 秒没有按键也没有输出后
  调光 30%，有输出流入或发送完成时保持点亮。

## 4. 命令库（cc_cmd，[PURE]，主机测试冻结）

单命令显示文本 ≤21 字符（行宽预算），发送行长 ≤32 字节，全 ASCII。
组：GEN（PROMPT 即单发 CR / enable / logout）、HW（disp version / device /
environment / power / fan / cpu-usage / memory-usage / int brief / ip int
brief / lldp ne brief / alarm）、CS（show version / inventory / env all /
int status / ip int brief / cdp ne / log）、MAC（PATROL HW = screen-length
0 temporary + 5 条华为巡检；PATROL CS = terminal length 0 + 5 条思科巡检）。
连接成功自动发一个 CR 取提示符。回显按 7 位可打印过滤、剥 ANSI 转义
（ESC 至字母）、丢 \r、软折行 28 列。

## 5. 技术架构

```text
main/
  cc_cmd.h/.c    - [PURE] 命令表（组标签/单命令/宏）+ 完整性访问器 + 按 MTU
                   的分块发送计划
  cc_rxbuf.h/.c  - [PURE] 回显环形缓冲：ANSI 剥除、\r 丢弃、28 列软折行、
                   行计数、窗口切片查询
  cc_ble.h/.c    - NimBLE central 引擎：扫描（名字+RSSI，滤无名）→ 连接 →
                   MTU 交换 → 候选服务发现 → 按属性选 write/notify 特征 →
                   CCCD 订阅 → 发送队列（单行/宏 300ms 逐行）→ 事件上报队列
                   （96 字节回显事件，丢块计数）
  cc_ui.h/.c     - SCAN / LINK / OUTPUT 三屏（家族夜航蓝：bg 0x1B263B /
                   卡 0x24344D / 边 0x3A4C6E / muted 0x8D99AE / 青 0x4EA8DE）
  main.c         - BSP 初始化 → 事件队列（按键/1Hz/BLE，各 32 条）→ BLE
                   桥接任务（转发不丢弃）→ 单派发任务
                   （bsp_lvgl_lock 下改 UI）+ 闲置电源策略 + key_guard
tests/test_cc_cmd.c, tests/test_cc_rxbuf.c
```

时钟与线程：NimBLE host 回调不触 LVGL；一切 UI 变更经事件队列在派发任务
（持 bsp_lvgl_lock）完成；发送泵在独立低优先级任务里 vTaskDelay 节流。

## 6. 风险与默认决策

| 决策 | 取值 | 理由 |
| --- | --- | --- |
| 不配对不加密 | 适配器均开放链路 | 配对在 Windows 侧已被证伪为主控端死路（OTP v1.5 笔记反向适用） |
| 特征按属性挑而非写死 UUID | 四类适配器特征 UUID 不一 | 一次覆盖 NUS/JDY/HM-10/Telink |
| 显示用缩写命令（disp ip int brief 等） | 行宽预算 + 网工惯用 | VRP/IOS 前缀缩写等价 |
| 软折行 28 列 + 每行一个裁剪单元 | 224px；Montserrat 14 每字形 3.9–15.8px | 窗口滚动算术精确；超宽行右缘截断，绝不把下方行挤到胶囊底下 |
| 深睡仅 SCAN 态 | 巡检中绝不睡 | OTP 联机睡死教训 |
| 风险：C3 central + LVGL 共存内存 | 双门禁 + 真机确认 | NimBLE 已与 LVGL 共存（OTP v1.5），central 增量小 |

## 7. 交付报告格式

Build / Host tests / Device tests / Unverified 分列。真机检查单：扫描发现
适配器、连接与自动 CR、单命令往返、宏逐行、滚屏、断开重连、SCAN 深睡唤醒。对端：2026-11-30 起为 BCL60-BLE（FFE0 服务，FFE1 可写带 notify）。
