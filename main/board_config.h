/**
 * @file board_config.h
 * @brief 硬件引脚与全局常量（ESP32-S3 N16R8 + 1.3" 7 针 ST7789 + SPI microSD）
 *
 * 引脚命名按屏幕/模块丝印，方便对着实物接线：
 *
 *   7 针 TFT       丝印    GPIO      说明
 *   ├─ SCL         时钟     12       SPI2(FSPI) SCK
 *   ├─ SDA         数据     11       SPI2 MOSI
 *   ├─ RES         复位     14
 *   ├─ DC          数据/命令 13
 *   ├─ BLK         背光     21       LEDC PWM 调光
 *   ├─ VCC         供电     3V3
 *   └─ GND         地       GND
 *   注：7 针模块没有 CS，模块内部 CS 已接地 -> LCD_PIN_CS = -1
 *
 *   microSD 模块   丝印    GPIO      说明
 *   ├─ SCK         时钟      7       SPI3(HSPI)，独立总线
 *   ├─ MOSI        数据      6
 *   ├─ MISO        数据      5       必须接
 *   └─ CS          片选      4
 *
 *   按键：一端 GPIO1，一端 GND（内部上拉，按下为低）
 *
 * N16R8 上必须避开的引脚：
 *   - GPIO33..37：八线（OPI）PSRAM / Flash 占用
 *   - GPIO19/20 ：USB D-/D+（USB 模式要用）
 *   - GPIO0/3/45/46：strapping（按键因此放在 GPIO1，不占 GPIO0）
 */
#pragma once

#include "driver/spi_master.h"

/* ================= TFT（ST7789 240x240，SPI2/FSPI） ================= */
#define LCD_SPI_HOST        SPI2_HOST

#define LCD_PIN_SCL         12      /* 丝印 SCL = SPI SCK */
#define LCD_PIN_SDA         11      /* 丝印 SDA = SPI MOSI */
#define LCD_PIN_RES         14      /* 丝印 RES = 复位 */
#define LCD_PIN_DC          13      /* 丝印 DC  = 数据/命令 */
#define LCD_PIN_BLK         21      /* 丝印 BLK = 背光，PWM 调光 */
#define LCD_BACKLIGHT_PERCENT 40     /* 开机背光亮度 0-100；0 = 关背光（画面还在，只是不发光） */
#define LCD_PIN_CS          (-1)    /* 7 针模块无 CS：模块内部接地 */

/* 兼容旧命名（代码其它地方用这套） */
#define LCD_PIN_SCLK        LCD_PIN_SCL
#define LCD_PIN_MOSI        LCD_PIN_SDA
#define LCD_PIN_RST         LCD_PIN_RES
#define LCD_PIN_BL          LCD_PIN_BLK

#define LCD_H_RES           240
#define LCD_V_RES           240
#define LCD_PCLK_HZ         (24 * 1000 * 1000)  /* 卖家库用 24 MHz；实测 30 MHz 也稳，40 MHz 黑屏 */
#define LCD_SPI_MODE        3                   /* ⚠️ 这块屏在 IDF 下只有 mode 3 能出图（mode 0/2 全黑） */
#define LCD_Y_GAP           0       /* 部分 240x240 模块 GRAM 从第 80 行开始：改成 80 */
#define LCD_USE_INVERT      1       /* 卖家库 init 里是 INVON */

/* 画面方向（配合分光棱镜/安装姿态）
 * LCD_MIRROR_* 走面板 MADCTL 硬件镜像——这块屏实测会绕 GRAM 边界折行，别用。
 * LCD_FLIP_* 用软件翻转（送屏前整幅行/列倒序），确定可靠。
 * X+Y 同时开 = 整幅画面旋转 180°，代码里的顶/底/左/右都按旋转后的来。 */
#define LCD_MIRROR_X        0
#define LCD_MIRROR_Y        0
#define LCD_FLIP_X          1       /* 整幅画面左右翻转 */
#define LCD_FLIP_Y          0       /* 棱镜本身左右镜像，X=1/Y=0 后最终观感才是 180° 旋转 */

/* ---- 行走模式 ---- */
/* 素材走正常库结构：/sdcard/<角色名>/Move.efc（动作名固定为 Move） */
#define WALK_ACTION_NAME    "Move"
#define WALK_SPEED_PX       2       /* 每个动画帧水平位移 2 像素 */

/* 开机自检：红/绿/蓝全屏 + 背光开合。屏幕确认正常后改成 0。 */
#define DISPLAY_SELFTEST    0

/* 开机四角色块测试图：确认 180° 旋转是否真的生效，测完改 0 */
#define DISPLAY_TEST_PATTERN 0

/* 接线探针：开机依次试 8 组引脚，每组一个纯色。定位完改成 0。 */
#define DISPLAY_PROBE       0

/* ================= microSD（SPI3/HSPI） ================= */
#define SD_SPI_HOST         SPI3_HOST
#define SD_PIN_SCLK         7
#define SD_PIN_MOSI         6
#define SD_PIN_MISO         5
#define SD_PIN_CS           4
#define SD_MOUNT_POINT      "/sdcard"
#define SD_SPI_FREQ_KHZ     (20000) /* 16 GB 高速卡；不稳就降到 10000 */

/* ================= 按键 ================= */
/* 一端 GPIO1，一端 GND；内部上拉，按下为低。
 * 原来规划的是 GPIO0，但 GPIO0 是 strapping 脚——上电按住会进 UART 下载模式，
 * 固件根本不跑。改到 GPIO1 后就没有这个限制：按住再上电也能进 USB 模式。 */
#define PIN_BUTTON          1
/* 上电立即检测：在这个窗口内 GPIO1 为低（按住）就进 USB 模式。
 * 只做几十毫秒消抖，不再长时间等待。 */
#define BOOT_BTN_DEBOUNCE_MS 30

/* ================= 播放参数 ================= */
#define PLAYER_FRAME_MS     67      /* .efc 不存帧率：默认 15 fps */
#define GROUPS_PER_CHAR     2       /* 同一干员的动作全部播完 2 轮后换干员 */

/* 普通动作（除 Move / Interact）每次播放时长：random(EFC_T_MIN, EFC_T_MAX) 秒，
 * 时间到后等本轮 EFC 播完再换下一个动作。 */
#define EFC_T_MIN           15
#define EFC_T_MAX           20

/* Move.efc 行走：经过屏幕中间点第 MOVE_N 次时结束（从中间出发算第 1 次）。 */
#define MOVE_N              5       /* Move.efc 为 93px 宽时约 20s（每 ~5s 经过一次中心） */
/* 精灵宽度 >= 屏幕宽度时不会移动（不经过中间点），用时间兜底结束 */
#define MOVE_FALLBACK_MS    20000

#define PLAYER_TASK_STACK   8192
#define PLAYER_TASK_PRIO    5

/* ================= 素材命名规则 ================= */
/* 目录形式（推荐）: /sdcard/<角色名>/<动作名>.efc
 * 平铺形式        : /sdcard/<角色名>__<动作名>.efc   （双下划线分隔）
 */
#define FLAT_SEPARATOR      "__"

/* ================= 编译期引脚合法性检查 ================= */
/* GPIO33..37 被 N16R8 的八线 PSRAM/Flash 占用，任何信号都不许用 */
#define PIN_RANGE_FORBIDDEN(p)  ((p) >= 33 && (p) <= 37)

/* GPIO19/20 是 USB D-/D+，USB MSC 模式要用 */
#define PIN_IS_USB(p)           ((p) == 19 || (p) == 20)

_Static_assert(!PIN_RANGE_FORBIDDEN(LCD_PIN_SCL), "LCD SCL must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(LCD_PIN_SDA), "LCD SDA must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(LCD_PIN_RES), "LCD RES must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(LCD_PIN_DC),  "LCD DC must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(LCD_PIN_BLK), "LCD BLK must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(SD_PIN_SCLK), "SD SCK must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(SD_PIN_MOSI), "SD MOSI must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(SD_PIN_MISO), "SD MISO must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(SD_PIN_CS),   "SD CS must not be GPIO33..37 (N16R8 PSRAM/Flash)");
_Static_assert(!PIN_RANGE_FORBIDDEN(PIN_BUTTON),  "BUTTON must not be GPIO33..37 (N16R8 PSRAM/Flash)");

_Static_assert(!PIN_IS_USB(LCD_PIN_SCL) && !PIN_IS_USB(LCD_PIN_SDA) &&
               !PIN_IS_USB(LCD_PIN_RES) && !PIN_IS_USB(LCD_PIN_DC) &&
               !PIN_IS_USB(LCD_PIN_BLK), "TFT pins must not use USB D-/D+ (GPIO19/20)");

_Static_assert(!PIN_IS_USB(SD_PIN_SCLK) && !PIN_IS_USB(SD_PIN_MOSI) &&
               !PIN_IS_USB(SD_PIN_MISO) && !PIN_IS_USB(SD_PIN_CS),
               "SD pins must not use USB D-/D+ (GPIO19/20)");

_Static_assert(LCD_PIN_CS == -1 || (LCD_PIN_CS >= 0 && !PIN_RANGE_FORBIDDEN(LCD_PIN_CS)),
               "LCD CS invalid: 7-pin module must use -1");

/* TFT 与 SD 分别在不同 SPI 控制器上，同一条总线内的信号必须互不相同 */
_Static_assert(LCD_PIN_SCL != LCD_PIN_SDA && LCD_PIN_SCL != LCD_PIN_DC &&
               LCD_PIN_SCL != LCD_PIN_RES && LCD_PIN_SCL != LCD_PIN_BLK,
               "TFT pin duplicated");
_Static_assert(LCD_PIN_SDA != LCD_PIN_DC && LCD_PIN_SDA != LCD_PIN_RES &&
               LCD_PIN_SDA != LCD_PIN_BLK && LCD_PIN_DC != LCD_PIN_RES &&
               LCD_PIN_DC != LCD_PIN_BLK && LCD_PIN_RES != LCD_PIN_BLK,
               "TFT pin duplicated");
_Static_assert(SD_PIN_SCLK != SD_PIN_MOSI && SD_PIN_SCLK != SD_PIN_MISO &&
               SD_PIN_SCLK != SD_PIN_CS && SD_PIN_MOSI != SD_PIN_MISO &&
               SD_PIN_MOSI != SD_PIN_CS && SD_PIN_MISO != SD_PIN_CS,
               "SD pin duplicated");
