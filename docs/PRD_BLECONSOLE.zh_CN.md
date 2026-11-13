<p align="right"><a href="PRD_BLECONSOLE.md">English</a> | 简体中文</p>

# BLE CONSOLE - 蓝牙串口巡检控制台

> 状态：开发中
> 硬件：FoloToy AI Passport（ESP32-C3、240x320 ST7789P3、三 ADC 按键）；无音频需求
> 目标分支：feature/ble-console（基 origin/main 1c9e8b1）
> PRD 版本：v1.0（2026-11-13 初版：BLE central 巡检控制台——扫描连接 BLE 透传型
> 串口适配器，向交换机/路由器 console 口发送内置运维命令库并滚屏查看回显；
> 可行性结论见 D:\claude\ai-passport-ble-serial-feasibility.md，2026-10-21）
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
- 服务识别：按候选 UUID 逐个 `disc_svc_by_uuid`：NUS
  `6e400001-b5a3-f393-e0a9-e50e24dcca9e` → `FFF0` → `FFE0` → `AE00`；
  特征不写死 UUID，按属性挑：write = 首个含 WRITE/WRITE_NR 的特征，
  notify = 首个含 NOTIFY/INDICATE 的特征（含则找 0x2902 CCCD 并写 01 00）。
- 连接后 `ble_gattc_exchange_mtu`；发送 = `ble_hs_mbuf_from_flat` +
  `ble_gattc_write`（每行尾补 `\r\n`）；宏逐行间隔 300ms。
- 无 RTC / 无 NVS 需求 v1（不记历史）。

## 3. 界面与按键（240x320，Montserrat 14/20，全 ASCII）

| 屏 | 布局（像素预算） | 按键 |
| --- | --- | --- |
| SCAN | 标题 "SCAN" y10(20px)+右上电量；设备行 y38+33i h30（pad3，名字 20px LV_LABEL_LONG_DOT 上限 150px、右副行 RSSI 14px "−67"）；底部统计 y302 "N FOUND - SCANNING/IDLE"；胶囊 "OK: LINK   LONG: RESCAN" | UP/DOWN 选；OK 连接；长按 OK 重扫；开机自动扫 8s |
| LINK | 标题=对端名（20px 居中 LONG_DOT 150px，与右上电量留距）；状态行 y34 "LINK -67dBm MTU 247"（14px muted）；命令行 y54+33i h30（左=命令文本 14px ≤21 字符 ≈158px，右=组标签 GEN/HW/CS/MAC ≤34px，合计 ≤202px 行内宽）；胶囊 "OK: SEND   LONG: VIEW" | UP/DOWN 滚列表；OK 发送（宏=逐行）；长按 OK 进 OUTPUT |
| OUTPUT | 标题 "OUTPUT" y10；副行 y32 "%u LINES"（14px）；回显区 x8 y52 w224 h228：10 逻辑行窗口（14px 行高 16px，视宽列 28 字符——超长行在纯模块内软折行）；胶囊 "OK: CMD   LONG: UNLINK" | UP/DOWN 整窗滚动（DOWN 钳到末窗）；OK 回 LINK；长按 OK 断开回 SCAN |

- 返回规则：每屏恰有一个手势回上级（OUTPUT/LINK 长按=断开，CAPS 见胶囊提示）。
- 空扫描态：屏中提示 "NO DEVICES - LONG OK TO SCAN"。
- 电源：SCAN 闲置 10s 调光 30%、60s 深睡（按键唤醒，key_guard 强制接线）；
  SCANNING/LINK/OUTPUT 不睡。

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
  cc_cmd.h/.c    - [PURE] 命令表（组标签/单命令/宏）+ 完整性访问器
  cc_rxbuf.h/.c  - [PURE] 回显环形缓冲：ANSI 剥除、\r 丢弃、28 列软折行、
                   行计数、窗口切片查询
  cc_ble.h/.c    - NimBLE central 引擎：扫描（名字+RSSI，滤无名）→ 连接 →
                   MTU 交换 → 候选服务发现 → 按属性选 write/notify 特征 →
                   CCCD 订阅 → 发送队列（单行/宏 300ms 逐行）→ 事件上报队列
  cc_ui.h/.c     - SCAN / LINK / OUTPUT 三屏（家族夜航蓝：bg 0x1B263B /
                   卡 0x24344D / 边 0x3A4C6E / muted 0x8D99AE / 青 0x4EA8DE）
  main.c         - BSP 初始化 → 事件队列（按键/1Hz/BLE）→ 单派发任务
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
| 软折行 28 列 | 224px÷7.7px(14px) | 窗口滚动算术精确，长行不爆屏 |
| 深睡仅 SCAN 态 | 巡检中绝不睡 | OTP 联机睡死教训 |
| 风险：C3 central + LVGL 共存内存 | 双门禁 + 真机确认 | NimBLE 已与 LVGL 共存（OTP v1.5），central 增量小 |

## 7. 交付报告格式

Build / Host tests / Device tests / Unverified 分列。真机检查单：扫描发现
适配器、连接与自动 CR、单命令往返、宏逐行、滚屏、断开重连、SCAN 深睡唤醒。
对端联调依赖采购的适配器到位——到位前的真机项仅覆盖开机与 UI 走查。
