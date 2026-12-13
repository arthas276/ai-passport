<p align="right">
  <strong>简体中文</strong> · <a href="README.md">English</a>
</p>

# 密码卡

密码卡把 FoloToy AI Passport 变成一张离线的派生密码卡：设备上只保存一张由
128-bit 种子派生的固定 8 × 10 字符网格，每个站点只是网格上的一个位置——不存
任何密码、不联网，同一种子就能在任意一台设备上复现同一张卡。v1.3 新增电脑
联机（数据线或蓝牙，从浏览器或命令行工具管理站点）、可打印的钱包卡和夜航蓝
配色。

## 使用方法

1. 首次开机时，设备用 `esp_fill_random` 生成 128-bit 种子，并把它展开成
   55 字符去混淆字母表（去掉 `0/O/o`、`1/l/I/i`）上的固定 8 × 10 字符网格。
   种子保存在设备上的一个 NVS blob 里。
2. 每个站点只记「行 + 列 + 长度 + 模式」：密码就是 80 格流上从该位置起的
   连续若干格，越过末尾回绕；普通密码 4-16 位。
3. PIN 模式从同一种子、站点位置和「PIN1」域标记派生 4-6 位纯数字——任意
   设备可重建，但永不印在卡上。
4. 密码默认遮蔽：短按 OK 显示 8 秒并配缩短的倒计时条，到时自动遮回；任何
   其他键立即遮蔽。

## 电脑联机

设置里有一页「电脑联机」。页面开着时，两条通道同时可用，设备保持唤醒；
按任意键退出。

- 配套网页：<https://arthas276.github.io/ai-passport/pwcard_ble.html>，
  用 Chrome 或 Edge 打开（手机上仅安卓 Chrome）。页面源文件是本分支的
  [`tools/pwcard_ble.html`](tools/pwcard_ble.html)。网页和下面的命令行工具都
  能列出、增删改站点，导出与恢复备份，生成可打印的名片尺寸钱包卡：卡上只有
  标题、8 × 10 字符网格（列头与行号）和可选的校验码页脚。
- 数据线（Web Serial）：插好 USB 数据线，点「数据线连接」，在浏览器弹窗里
  选设备的串口即可，无需配对。
- 蓝牙（Web Bluetooth）：链路加密，配对会被保存——最多记住 3 台设备，存满
  后挤掉最旧的一台。Windows 无法从网页发起配对：先在系统蓝牙设置里配对
  `PWCARD-LINK`，再回到网页连接；还没配对时不要点「已配对，继续连接」——
  不仅连不上，还可能让系统的蓝牙配对暂时失灵，电脑上更省事的是插数据线。
  安卓上网页会等配对，最多 20 秒（安卓真机尚未验证）。
- 命令行：[`tools/pwcard_tool.py`](tools/pwcard_tool.py) 需要 Python 3 与
  pyserial。在仓库的 `tools/` 目录里运行，例如
  `python pwcard_tool.py --port COM3 list`，并先在设备上打开电脑联机页。

产品需求与行为细节见
[`docs/PRD_PWCARD.zh_CN.md`](docs/PRD_PWCARD.zh_CN.md)
（English: [`docs/PRD_PWCARD.md`](docs/PRD_PWCARD.md)）。

## 隐私与安全

- 密码在设备上由种子和站点参数离线派生，全程离线，不上传任何内容。
- 种子只存于设备；只有用户主动导出备份时才以明文离开设备，请妥善保管备份
  文件。
- 蓝牙应答只在加密链路上发送，未配对的设备无法旁听。
- 可打印的钱包卡有标题、网格和可选的校验码页脚：不印 PIN 值、不印站点
  清单、也不印种子。

这是防肩窥、防顺手翻查的保护，不是密码管理器替代品，也不防胁迫。

## 兼容性

- 适用 FoloToy AI Passport 标准设备（ESP32-C3、8 MB Flash）。
- v1.0 / v1.2 保存的数据自动迁移，老站点密码一位不差。
- 升级注意：只有分段刷写（bootloader、分区表、应用各刷各的地址，例如
  `idf.py flash`）才保留数据。合并镜像从 `0x0` 整片写入会覆盖 NVS 分区：
  种子、站点和蓝牙配对记录全部清空。升级前先通过电脑联机导出备份。
- 整片刷写后，设备把空的存储当作正常首启处理；已有数据读不出来时，设备
  停在「存储不可用」页，等确认后才重建，绝不自动擦除。
- 设备丢失配对记录后，先在系统蓝牙设置里删除 `PWCARD-LINK`，再重新配对。

## 构建与安装

使用 ESP-IDF 5.5.3，并遵循仓库的
[构建与验证指南](docs/development/engineering/build-and-test.zh_CN.md)
（English:
[`build-and-test.md`](docs/development/engineering/build-and-test.md)）：

```bash
source /path/to/esp-idf/export.sh
./tools/validate.sh --firmware   # 编译并验证 0x0 合并镜像（隔离的临时构建目录、干净的 sdkconfig）
idf.py set-target esp32c3        # 可选：全新检出后、且要直接使用 idf.py 时才执行
```

把验证通过的合并镜像 `build/FoloToy-AI-Passport-full.bin` 从 `0x0` 写入
（见[环境引导](docs/development/engineering/environment-setup.zh_CN.md)，
English:
[`environment-setup.md`](docs/development/engineering/environment-setup.md)）：

```bash
python -m esptool --chip esp32c3 -p <port> -b 460800 \
    write-flash 0x0 build/FoloToy-AI-Passport-full.bin
```

发布和安装只使用合并镜像 `build/FoloToy-AI-Passport-full.bin`；应用单镜像
`build/FoloToy-AI-Passport.bin` 不含 bootloader 和分区表。写入合并镜像可能
重置 NVS——设备上已有数据时，先导出备份，或改用分段 `idf.py flash`；不要
把 `erase-flash` 当作常规步骤。

## 发布

- 当前版本：v1.3（社区修订 8290）。
- 社区页面：<https://ai-passport.folotoy.cn/plays/?slug=community-008b1882>
- 源码：`arthas276/ai-passport`，分支 `feature/pwcard`
  （<https://github.com/arthas276/ai-passport/tree/feature/pwcard>）。
