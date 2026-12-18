# ESP32-S3 EFC 播放器（ESP-IDF）

ESP32-S3 N16R8 + 1.3" ST7789（240×240）+ SPI microSD。
上电选模式：**显示模式**（循环播放 SD 卡里的 `.efc`）或 **USB 模式**（把 SD 卡暴露成 U 盘）。

当前实现范围：USB/显示模式切换 + 单个角色单个动作的循环播放，另外把「多动作轮换 / 多角色切换 / 按键切角色」的状态机也一并写好了（只有 1 个角色 1 个动作时会自然退化成循环播放）。

---

## 1. 接线

| 模块 | 丝印 | GPIO | 对应宏 | 说明 |
| --- | --- | ---: | --- | --- |
| 7 针 TFT | SCL | 12 | `LCD_PIN_SCL` | SPI2（FSPI）SCK |
| | SDA | 11 | `LCD_PIN_SDA` | SPI2 MOSI |
| | RES | 14 | `LCD_PIN_RES` | 复位 |
| | DC | 13 | `LCD_PIN_DC` | 数据/命令 |
| | BLK | 21 | `LCD_PIN_BLK` | LEDC PWM 调光，默认 100% |
| | VCC / GND | 3V3 / GND | — | |
| | （无 CS） | — | `LCD_PIN_CS = -1` | 7 针模块内部 CS 已接地 |
| microSD | SCK | 7 | `SD_PIN_SCLK` | SPI3（HSPI），独立总线 |
| | MOSI | 6 | `SD_PIN_MOSI` | |
| | MISO | 5 | `SD_PIN_MISO` | 必须接 |
| | CS | 4 | `SD_PIN_CS` | 必须接 |
| 按键 | — | 1 | `PIN_BUTTON` | 一端 GPIO1，一端 GND；内部上拉。**不用 GPIO0**（strapping，上电按住会进下载模式） |

> 屏和 SD 在两套 SPI 总线上，互不干扰。

### ⚠️ 这块 1.3" ST7789 的实测参数（踩过的坑）

用卖家提供的 Arduino 库（`Arduino-ST7789-Library`）在同一接线下交叉验证后，定下来这几条：

| 参数 | 值 | 原因 |
| --- | --- | --- |
| `LCD_SPI_MODE` | **3** | 这块屏在 IDF 下只有 mode 3 能出图；mode 0 / mode 2 全黑（虽然卖家库用软件 SPI 逐位翻转相当于 mode 0，但 IDF 的 SPI 外设行为不同） |
| 像素字节序 | **需要交换高低字节** | ST7789 要求高字节先发，ESP32 是小端。代码里由 `display_color_fix()` 做 `(c >> 8) \| (c << 8)`；不做的话表现为红变蓝、绿变品红、蓝变绿 |
| `LCD_USE_INVERT` | **1**（发 INVON） | 与卖家库一致 |
| `LCD_PCLK_HZ` | 24 MHz | 实测 1–30 MHz 可用，40 MHz 黑屏 |
| `LCD_MIRROR_Y` | 1 | 配合**分光棱镜**观察，画面上下颠倒；X 为左右镜像 |

> 如果换了同型号但不同批次的模块出现颜色/方向异常，优先调这三个：`LCD_SPI_MODE`、`display_color_fix()` 是否启用、`LCD_MIRROR_X/Y`。
>
> `board_config.h` 里有**编译期断言**：任何引脚落到 GPIO33..37（N16R8 的八线 PSRAM/Flash）或 GPIO19/20（USB D-/D+），编译直接失败；同一总线内信号重复也会失败。跨总线的重复在启动时由 `pins_check()` 打日志。
> 若屏显示错位/被裁，把 `board_config.h` 的 `LCD_Y_GAP` 改成 `80`（部分 240×240 模块的 GRAM 从第 80 行开始）。
> 颜色反相就把 `LCD_USE_INVERT` 置 0。

---

## 2. SD 卡放什么

**目录形式（推荐）**

```
/sdcard/
├─ 拉普兰德/
│   ├─ idle.efc
│   └─ walk.efc
├─ 德克萨斯/
│   └─ idle.efc
├─ 说明书.pdf          ← 自动忽略
```

**平铺形式**（也可以，用双下划线分隔）

```
/sdcard/拉普兰德__idle.efc
/sdcard/德克萨斯__walk.efc
```

规则：

- 只认 `.efc`，其它扩展名（`.pdf`、`.txt`…）全部忽略并打日志；
- 没有 `.efc` 的子目录整目录忽略；
- 双下划线 `__` 之后的才是动作名，所以角色名里可以有 `-`、空格、中文；
- 上限：16 个角色 × 每个 16 个动作（`library.h` 里可改）。

### ⚠️ 卡必须是 FAT32

显示模式用 FATFS 读文件，**ESP-IDF 的 FATFS 不支持 exFAT**。16 GB 卡如果被 Windows 格式化成 exFAT，会直接显示 **No SD**。请用 FAT32 格式化（或用 SD Card Formatter）。

（USB 模式是裸扇区透传，任何文件系统都能被电脑识别——所以"卡是 exFAT 读不了"这种情况，你还能用 USB 模式把卡拿出来重新格式化。）

---

## 3. 编译 / 烧录

> **IDF 版本**：本工程在 **v5.5.6** 和 **v6.1.1** 上都验证过能编译。
> `esp_tinyusb` 由组件管理器按 IDF 版本自动选（5.x→1.7.6~2，6.x→3.0.1），
> `usb_mode.c` 里用 `__has_include` 同时兼容两代 MSC API。

### 用 VSCode 的 ESP-IDF 插件

1. 打开文件夹 `G:\EmbeddedSystem\esp32_efc_player`；
2. 选目标 **esp32s3**，选串口；
3. 点「Build」。首次配置会：
   - 应用 `sdkconfig.defaults`（16 MB flash、OPI PSRAM、MSC 打开）；
   - 通过组件管理器拉取 `espressif/esp_tinyusb`（需要联网一次）。

### 命令行（工作区自带 IDF v5.5.6）

```bat
cd G:\EmbeddedSystem\esp32_efc_player
build.cmd set-target esp32s3
build.cmd build
build.cmd -p COMx flash monitor
```

`build.cmd` 只是 `env.cmd` + 打开组件管理器 + 把组件缓存指向工作区（默认的 `%LOCALAPPDATA%\Espressif` 在这台机器上建不出来），并且用 `-B build-5.5`，**不会碰插件的 `build\`**。

### ⚠️ 不要在两套 IDF 之间来回切

`build\`、`dependencies.lock`、`managed_components\` 都是**跟着 IDF 版本走**的：

- VSCode（v6.1.1）→ `esp_tinyusb 3.0.1`
- 命令行 5.5.6 → `esp_tinyusb 1.7.6~2`

混用会报看起来毫不相干的错，比如：

```
__main__.py: error: argument --interface_version: invalid choice: 5 (choose from 0, 1, 2, 3, 4)
```

这是因为旧 `build/` 里缓存了 5.5.6 的 python（组件管理器 2.5.2 只到接口版本 4），而 IDF 6.1.1 要用 5。
换 IDF 前先清干净：

```bat
rmdir /s /q build
rmdir /s /q managed_components
del dependencies.lock sdkconfig
```

当前编译结果：**382 KB** 固件，app 分区 3 MB，余量充足。

---

## 4. 模式选择（重要）

上电**立即**检测 GPIO1（几十毫秒消抖）：上电前就按住 → USB 模式；否则进入显示模式。

按键用的是 **GPIO1**（不是 GPIO0）：GPIO0 是 ESP32-S3 的 strapping 脚，上电瞬间按住会让芯片进 UART 下载模式、固件根本不跑。GPIO1 没有这个限制，所以**按住再上电**也能可靠进 USB 模式，不需要卡 0.5 秒窗口。

进 USB 模式后串口会打印 `-> USB MSC mode`，屏幕背光关闭，电脑上出现一个 U 盘。

USB 模式下：屏幕背光关闭，SD 卡以 MSC 设备出现在电脑上（拔插即可读写），**不挂载 FAT**，所以 exFAT 也能读写。

---

## 5. 播放逻辑（正式版）

### 干员（SD 卡上含 .efc 的文件夹）

- 启动时 `library_scan()` 遍历 SD 根目录：只收**含 .efc 的文件夹**，空文件夹/只有说明文件的文件夹自动忽略；根目录的 pdf/txt/png/jpg 也忽略。
- 干员**不放回随机抽取**：候选池洗牌后依次取，全部播完一轮后重置候选池再洗牌。
- 只有一个干员时，一直播放它（无需抽取）。
- 整张卡没有任何有效 .efc → 屏幕显示 **No File**。
- 没有卡 → **No SD**。

### 动作（当前干员文件夹内的 .efc）

- 动作同样**不放回随机抽取**，全部播完算一轮，重新洗牌。
- 一个干员的动作播满 `GROUPS_PER_CHAR`（默认 **2**）轮后，切换到下一个干员。
- **`Move.efc`**：进入行走模式（底部正中出发，每帧 `WALK_SPEED_PX=2` px，碰边镜像转身）。
  从中间出发算第 1 次，**经过屏幕中间点第 `MOVE_N` 次**（默认 5；当前 93px 宽的 Move.efc 约 20 s）后结束，抽下一个动作。
  宽度 = 屏幕宽度时不移动，用 `MOVE_FALLBACK_MS`（20 s）兜底结束。
- **`Interact.efc`**：参与正常抽选，但**只播一轮**，播完立刻抽下一个。
- **其它动作**：每次播放 `random(EFC_T_MIN, EFC_T_MAX)` 秒（默认 **15–20 s**），到点后等**本轮**播完（不再循环）再抽下一个。
- 所有动作循环播放直到时间/次数到；素材尺寸大于屏幕会被拒绝并打日志。

### 按键（GPIO1，内部上拉，按下为低，30 ms 消抖）

| 操作 | 行为 |
| --- | --- |
| 短按（< 3 s） | 立刻终止当前素材，抽当前干员的**下一个动作**（抽选规则不变） |
| 长按 ≥ 3 s | 立刻终止当前素材，按干员抽取规则切换**下一个干员** |
| 开机前按住 | 进入 USB MSC 模式（把 SD 卡当 U 盘） |

### 其它

| 项 | 说明 |
| --- | --- |
| 显示位置 | 水平居中、底边贴屏幕底部（按旋转后的画面定义） |
| 帧率 | `.efc` 不存帧率，固定 `PLAYER_FRAME_MS = 67`（≈15 fps） |
| 背光 | 开机亮度 `LCD_BACKLIGHT_PERCENT`（默认 40）；本版长按已改为切干员，不再切换背光 |

显示位置：**水平居中、底边贴屏幕底部**（沿用之前的约定）。片段尺寸大于屏幕时会被拒绝并打日志。

`.efc` 不存帧率，播放间隔固定 `PLAYER_FRAME_MS = 67`（≈15 fps），在 `board_config.h` 里改。

### 显示方向（配合分光棱镜）

```c
// board_config.h —— 分光棱镜最终实测值
#define LCD_FLIP_X  1
#define LCD_FLIP_Y  0
```

- 分光棱镜本身是**左右镜像**的，所以固件只需要开 `LCD_FLIP_X` 把左右镜像抵消；
  四角色块实测（棱镜中）：左上红 / 右上绿 / 左下蓝 / 右下白 = 与逻辑画面一致。
- `LCD_FLIP_Y=1` 会变成上下翻转，`X=1,Y=1` 会变成"只上下翻"（被棱镜的左右镜像抵消掉 X）——都试错过。
- 用**软件翻转**（`display_draw_bitmap` 送屏前把整幅画面按行/列倒序），
  不用面板 MADCTL 硬件镜像（那块屏的硬件镜像会绕 GRAM 边界折行，实测不可靠）。
- **代码里的顶/底/左/右都按旋转后的画面来**：`player.c` 里的 `y = LCD_V_RES - h` 就是"底部对齐"。

### 行走模式（`/sdcard/<角色名>/Move.efc`）

按正常库结构放一个 `Move.efc`（240×240 或更小的透明底 GIF 用 `gif2efc` 转），上电后自动进入行走模式：
程序从 `library_scan` 的索引里找第一个带 `Move` 动作的角色，用它的 `Move.efc` 路径（没有就显示 `No Move`）。
测试阶段（`app_main.c`）目前只跑行走模式，普通角色/动作播放暂时跳过。

| 项 | 行为 |
| --- | --- |
| 素材 | `/sdcard/<角色名>/Move.efc`，角色原地行走的循环动画（迈腿等，无位移） |
| 初始位置 | 屏幕**底部正中**（底边贴底、水平居中） |
| 移动 | 动画每前进一帧，X 坐标变化 `WALK_SPEED_PX`（默认 **2 px**） |
| 右边界 | 精灵右边缘碰到屏幕右侧 → 把**精灵像素**水平镜像（沿垂直中心轴）→ 向左走 |
| 左边界 | 精灵左边缘碰到屏幕左侧 → 再次镜像 → 向右走 |
| 退出 | 短按按键回到普通播放；长按仍是背光开关 |
| 宽度=240 | 没有移动空间，原地循环播放不转身 |

> 镜像只作用于角色精灵本身（`player.c` 的 `mirror_sprite()`），不是把整屏画面翻转。

---

## 6. 代码结构

```
main/
├─ board_config.h   引脚 / 播放参数 / 命名规则
├─ app_main.c       上电选模式，显示模式流程
├─ display.c/.h     ST7789(esp_lcd) + LEDC 背光 + 5x8 点阵字库
├─ sd_card.c/.h     sdspi：挂载 FAT（显示模式）/ 只初始化（USB 模式）
├─ library.c/.h     扫描 SD，建立角色→动作索引
├─ player.c/.h      EFC 解码 + 动作/角色状态机 + 按键
└─ usb_mode.c/.h    TinyUSB MSC（裸扇区透传）
components/esp_efc_codec/   官方解码器（预编译 .a）
```

解码流程（和之前 Arduino 版一致）：

1. 整个 `.efc` 读进 PSRAM；
2. `esp_efc_dec_open()`；
3. 有透明色键就用 `esp_efc_dec_frame_with_alpha()`（RGB565A8），把 alpha=0 的像素就地填背景色，再整块推屏；
4. 无键直接 `esp_efc_dec_frame()` 推屏。

内存：180×180 有键 ≈ 97 KB（PSRAM），无键 ≈ 63 KB。

---

## 7. 已知限制 / 下一步

- **只验证到编译级**（本机没有板子）：烧录后请看串口日志，`[lib] found N character(s)` 和 `[player] clip ...` 能打出来说明链路正常。
- 时间显示（长按 3 秒开关）按你的要求**这版没做**，字库已经预留了 `0-9` 和 `:`。
- 动作时长只有"播一遍"，还没做 `T0` 超时切下一个动作；需要的话在 `player.c` 里加一个时间上限判断即可。
- 目前换角色时是瞬间清屏重画，没做过渡动效。
- 如果 SD 读卡不稳，把 `SD_SPI_FREQ_KHZ` 从 20000 降到 10000。
