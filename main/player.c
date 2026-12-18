/**
 * @file player.c
 * @brief EFC 播放 + 动作/角色轮换状态机
 */
#include "player.h"
#include "board_config.h"
#include "display.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_efc_codec.h"

static const char *TAG = "player";

#define BG_COLOR  0x0000

typedef struct {
    library_t *lib;
    int        char_idx;

    /* 干员候选池：不放回抽取 */
    int op_order[LIB_MAX_CHARS];
    int op_len;
    int op_pos;

    /* 当前干员的动作顺序（0..n-1 的一个排列） */
    int order[LIB_MAX_ACTIONS];
    int order_len;
    int order_pos;
    int rounds;     /* 当前干员已完成的动作轮数 */

    /* 当前片段 */
    uint8_t            *blob;
    size_t              blob_len;
    esp_efc_dec_handle_t dec;
    esp_efc_dec_info_t  info;
    uint8_t            *fb;        /* 解码器输出（含 alpha 时为 RGB565A8），只读 */
    size_t              fb_len;
    uint16_t           *out;       /* 送屏缓冲（合成/翻转都在这上面做） */
    size_t              out_len;
    bool                has_key;
    int16_t             x, y;
} player_t;

static player_t s_p;

/* ---------------- 按键 ---------------- */
static int     s_btn_last = 1;
static int     s_btn_stable = 1;
static int64_t s_btn_change_us;
static bool    s_btn_armed;

static void button_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << PIN_BUTTON,
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    s_btn_last = s_btn_stable = gpio_get_level(PIN_BUTTON);
    s_btn_change_us = esp_timer_get_time();
    /* 开机时如果还按着（用于选模式的同一次按下），必须先松开才认新的一次按下 */
    s_btn_armed = (s_btn_stable == 1);
}

/* 按键事件 */
typedef enum {
    BTN_NONE = 0,
    BTN_SHORT,     /* 短按：当前干员的下一个动作 */
    BTN_LONG,      /* 长按（>=3s）：下一个干员 */
} btn_event_t;

#define BTN_LONG_US  (3000 * 1000)   /* 长按 3 秒：换下一个干员 */



static int64_t s_btn_press_us;
static bool    s_btn_long_fired;

static btn_event_t button_event(void)
{
    const int64_t now = esp_timer_get_time();
    int lvl = gpio_get_level(PIN_BUTTON);

    if (lvl != s_btn_last) {
        s_btn_last = lvl;
        s_btn_change_us = now;
        return BTN_NONE;
    }
    if (now - s_btn_change_us < 30000) {   /* 30 ms 去抖 */
        return BTN_NONE;
    }

    btn_event_t ev = BTN_NONE;

    if (lvl != s_btn_stable) {
        s_btn_stable = lvl;
        if (lvl == 1) {                     /* 松开 */
            if (s_btn_armed && !s_btn_long_fired) {
                ev = BTN_SHORT;
            }
            s_btn_armed = true;
            s_btn_long_fired = false;
        } else if (s_btn_armed) {           /* 按下沿 */
            s_btn_press_us = now;
            s_btn_long_fired = false;
        }
    }

    /* 按住不放、超过阈值时立刻触发一次长按（不等松开） */
    if (s_btn_stable == 0 && s_btn_armed && !s_btn_long_fired &&
        (now - s_btn_press_us) >= BTN_LONG_US) {
        s_btn_long_fired = true;
        ev = BTN_LONG;
    }
    return ev;
}

/* ---------------- 片段加载/释放 ---------------- */
static void unload_clip(void)
{
    if (s_p.dec) {
        esp_efc_dec_close(s_p.dec);
        s_p.dec = NULL;
    }
    if (s_p.blob) {
        free(s_p.blob);
        s_p.blob = NULL;
        s_p.blob_len = 0;
    }
    if (s_p.fb) {
        free(s_p.fb);
        s_p.fb = NULL;
        s_p.fb_len = 0;
    }
    if (s_p.out) {
        free(s_p.out);
        s_p.out = NULL;
        s_p.out_len = 0;
    }
    s_p.has_key = false;
}

static bool load_clip(const char *path)
{
    unload_clip();

    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "open '%s' failed", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) {
        fclose(f);
        ESP_LOGE(TAG, "'%s' is empty", path);
        return false;
    }

    uint8_t *blob = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!blob) {
        blob = malloc(len);
    }
    if (!blob) {
        fclose(f);
        ESP_LOGE(TAG, "no memory for %ld bytes", len);
        return false;
    }
    size_t rd = fread(blob, 1, len, f);
    fclose(f);
    if (rd != (size_t)len) {
        ESP_LOGE(TAG, "short read %u/%ld", (unsigned)rd, len);
        free(blob);
        return false;
    }

    esp_efc_dec_handle_t dec = NULL;
    esp_efc_err_t err = esp_efc_dec_open(blob, (size_t)len, &dec);
    if (err != ESP_EFC_OK) {
        ESP_LOGE(TAG, "dec_open '%s' failed: %d (PRED 编码？用 gif2efc.cmd 重编)", path, (int)err);
        free(blob);
        return false;
    }

    esp_efc_dec_info_t info;
    esp_efc_dec_get_info(dec, &info);

    if (info.width <= 0 || info.height <= 0 ||
        info.width > LCD_H_RES || info.height > LCD_V_RES) {
        ESP_LOGE(TAG, "clip %dx%d does not fit %dx%d screen, skip",
                 info.width, info.height, LCD_H_RES, LCD_V_RES);
        esp_efc_dec_close(dec);
        free(blob);
        return false;
    }

    const size_t pixels = (size_t)info.width * info.height;
    uint8_t *fb = heap_caps_malloc(pixels * 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!fb) {
        fb = heap_caps_malloc(pixels * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!fb) {
        fb = malloc(pixels * 2);
    }
    if (!fb) {
        ESP_LOGE(TAG, "no memory for framebuffer");
        esp_efc_dec_close(dec);
        free(blob);
        return false;
    }
    memset(fb, 0, pixels * 2);

    /* 先解一帧，让 color_key_index 生效 */
    if (esp_efc_dec_frame(dec, 0, (uint16_t *)fb) != ESP_EFC_OK) {
        ESP_LOGE(TAG, "decode frame 0 failed");
        free(fb);
        esp_efc_dec_close(dec);
        free(blob);
        return false;
    }
    esp_efc_dec_get_info(dec, &info);

    bool has_key = (info.color_key_index >= 0);
    if (has_key) {
        free(fb);
        fb = heap_caps_malloc(pixels * 3, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
        if (!fb) {
            fb = heap_caps_malloc(pixels * 3, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        }
        if (!fb) {
            fb = malloc(pixels * 3);
        }
        if (!fb) {
            ESP_LOGE(TAG, "no memory for RGB565A8 buffer");
            esp_efc_dec_close(dec);
            free(blob);
            return false;
        }
    }

    /* 送屏缓冲：解码器的 fb 是持久帧缓冲（未变化的块不会重写），
     * 所以绝对不能就地翻转/改色，必须合成到独立缓冲再送。 */
    uint16_t *out = heap_caps_malloc(pixels * 2, MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!out) {
        out = heap_caps_malloc(pixels * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!out) {
        out = malloc(pixels * 2);
    }
    if (!out) {
        ESP_LOGE(TAG, "no memory for output buffer");
        esp_efc_dec_close(dec);
        free(blob);
        free(fb);
        return false;
    }

    s_p.blob = blob;
    s_p.blob_len = (size_t)len;
    s_p.dec = dec;
    s_p.info = info;
    s_p.fb = fb;
    s_p.fb_len = pixels * (has_key ? 3 : 2);
    s_p.out = out;
    s_p.out_len = pixels * 2;
    s_p.has_key = has_key;

    s_p.x = (LCD_H_RES - info.width) / 2;
    /* 逻辑上始终底部对齐；上下翻转由 display 层统一处理 */
    s_p.y = LCD_V_RES - info.height;
    if (s_p.x < 0) {
        s_p.x = 0;
    }
    if (s_p.y < 0) {
        s_p.y = 0;
    }

    ESP_LOGI(TAG, "clip %s: %dx%d, %d frames, key=%s, at (%d,%d)",
             path, info.width, info.height, info.frame_count,
             has_key ? "yes" : "no", s_p.x, s_p.y);
    return true;
}

/* ---------------- 动作顺序 ---------------- */
static void shuffle_actions(player_t *p)
{
    const lib_char_t *c = &p->lib->chars[p->char_idx];
    p->order_len = c->n_actions;
    for (int i = 0; i < p->order_len; i++) {
        p->order[i] = i;
    }
    for (int i = p->order_len - 1; i > 0; i--) {
        int j = (int)(esp_random() % (uint32_t)(i + 1));
        int t = p->order[i];
        p->order[i] = p->order[j];
        p->order[j] = t;
    }
    p->order_pos = 0;
}

/* ---------------- 干员顺序（不放回随机） ---------------- */
static void shuffle_ops(player_t *p)
{
    const int n = p->lib->n_chars;
    p->op_len = n;
    for (int i = 0; i < n; i++) {
        p->op_order[i] = i;
    }
    for (int i = n - 1; i > 0; i--) {
        int j = (int)(esp_random() % (uint32_t)(i + 1));
        int t = p->op_order[i];
        p->op_order[i] = p->op_order[j];
        p->op_order[j] = t;
    }
    p->op_pos = 0;
}

/** 按不放回规则取下一个干员；候选池抽空后自动重置 */
static void next_operator(player_t *p)
{
    const int n = p->lib->n_chars;
    if (n <= 0) {
        return;
    }
    if (n == 1) {
        p->char_idx = 0;               /* 只有一个干员：一直播它 */
    } else {
        if (p->op_len != n || p->op_pos >= p->op_len) {
            shuffle_ops(p);
        }
        p->char_idx = p->op_order[p->op_pos++];
    }
    p->rounds = 0;
    shuffle_actions(p);                /* 新干员，动作池重置 */
    display_fill(BG_COLOR);
    ESP_LOGI(TAG, "operator [%d/%d] %s", p->op_pos, p->op_len,
             p->lib->chars[p->char_idx].name);
}

/* ---------------- 播放一个动作 ---------------- */
typedef enum {
    PLAY_DONE = 0,    /* 正常播完 */
    PLAY_SHORT,       /* 短按：切当前干员的下一个动作 */
    PLAY_LONG,        /* 长按（>=3s）：切下一个干员 */
} play_result_t;

static play_result_t play_move(player_t *p, const char *path);   /* 见下 */

/**
 * 普通动作：
 *  - Move     → 行走模式（play_move）
 *  - Interact → 只播一轮，播完立刻抽下一个
 *  - 其它     → 播 random(EFC_T_MIN, EFC_T_MAX) 秒，到点后等本轮播完再抽下一个
 */
static play_result_t play_action(player_t *p, const lib_action_t *act)
{
    if (strcasecmp(act->action, WALK_ACTION_NAME) == 0) {
        return play_move(p, act->path);
    }

    if (!load_clip(act->path)) {
        /* 坏文件：跳过（由上层换下一个动作） */
        vTaskDelay(pdMS_TO_TICKS(200));
        return PLAY_DONE;
    }

    const int frames = p->info.frame_count;
    if (frames <= 0) {
        unload_clip();
        return PLAY_DONE;
    }

    /* 切换素材前先清屏：不同片段尺寸/位置不同，不清会残留上一张的画面 */
    display_fill(BG_COLOR);

    const bool interact = (strcasecmp(act->action, "Interact") == 0);
    int32_t target_ms = 0;
    if (!interact) {
        int tmin = EFC_T_MIN, tmax = EFC_T_MAX;
        if (tmax < tmin) {
            tmax = tmin;
        }
        target_ms = (int32_t)(tmin + (int)(esp_random() % (uint32_t)(tmax - tmin + 1))) * 1000;
        ESP_LOGI(TAG, "  %s: play %d s", act->action, (int)(target_ms / 1000));
    }

    int frame = 0;
    const int64_t start_us = esp_timer_get_time();
    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(PLAYER_FRAME_MS > 0 ? PLAYER_FRAME_MS : 33);

    for (;;) {
        const size_t pixels = (size_t)p->info.width * p->info.height;
        if (p->has_key) {
            if (esp_efc_dec_frame_with_alpha(p->dec, frame, p->fb) == ESP_EFC_OK) {
                const uint16_t *color = (const uint16_t *)p->fb;
                const uint8_t *alpha = p->fb + pixels * 2;
                for (size_t i = 0; i < pixels; i++) {
                    p->out[i] = display_color_fix(alpha[i] ? color[i] : BG_COLOR);
                }
                display_draw_bitmap(p->x, p->y, p->info.width, p->info.height, p->out);
            }
        } else {
            if (esp_efc_dec_frame(p->dec, frame, (uint16_t *)p->fb) == ESP_EFC_OK) {
                const uint16_t *color = (const uint16_t *)p->fb;
                for (size_t i = 0; i < pixels; i++) {
                    p->out[i] = display_color_fix(color[i]);
                }
                display_draw_bitmap(p->x, p->y, p->info.width, p->info.height, p->out);
            }
        }

        btn_event_t ev = button_event();
        if (ev == BTN_SHORT) {
            unload_clip();
            return PLAY_SHORT;
        }
        if (ev == BTN_LONG) {
            unload_clip();
            return PLAY_LONG;
        }

        frame++;
        if (frame >= frames) {
            frame = 0;
            if (interact) {
                break;                       /* Interact：只播一轮 */
            }
            const int64_t elapsed_ms = (esp_timer_get_time() - start_us) / 1000;
            if (elapsed_ms >= target_ms) {
                break;                       /* 时间到：本轮播完，不再循环 */
            }
        }
        vTaskDelayUntil(&last, period);
    }

    unload_clip();
    return PLAY_DONE;
}

/* ---------------- 行走模式 ---------------- */
/* 素材：/sdcard/Move.efc（透明底 GIF 转的 EFC，角色原地行走）
 * 规则：
 *  - 初始在屏幕底部正中（底部对齐）
 *  - 每帧右移 WALK_SPEED_PX 像素，动画帧同步推进
 *  - 右边缘碰到屏幕右边 -> 把精灵像素水平镜像（转身），向左走
 *  - 左边缘碰到屏幕左边 -> 再次镜像，向右走
 */

/** 精灵像素按行左右翻转（沿垂直中心轴的 X 轴镜像） */
static void mirror_sprite(uint16_t *buf, int w, int h)
{
    for (int r = 0; r < h; r++) {
        uint16_t *row = buf + (size_t)r * w;
        for (int i = 0; i < w / 2; i++) {
            uint16_t tmp = row[i];
            row[i] = row[w - 1 - i];
            row[w - 1 - i] = tmp;
        }
    }
}

/** 用背景色擦掉一块矩形（精灵移动后露出的那条窄缝） */
static void erase_rect(int x, int y, int w, int h)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    const int rows = 16;
    uint16_t *buf = heap_caps_malloc((size_t)w * rows * sizeof(uint16_t),
                                     MALLOC_CAP_DMA | MALLOC_CAP_8BIT);
    if (!buf) {
        return;
    }
    const uint16_t bg = display_color_fix(BG_COLOR);
    for (size_t i = 0; i < (size_t)w * rows; i++) {
        buf[i] = bg;
    }
    for (int yy = 0; yy < h; yy += rows) {
        int n = (h - yy < rows) ? (h - yy) : rows;
        display_draw_bitmap(x, y + yy, w, n, buf);
    }
    free(buf);
}

/**
 * @brief 行走模式（Move.efc）：从底部正中出发，碰边镜像转身；
 *        经过屏幕中间点第 MOVE_N 次时结束（起始在中间算第 1 次）。
 */
static play_result_t play_move(player_t *p, const char *path)
{
    if (!path || !*path) {
        return PLAY_DONE;
    }
    if (!load_clip(path)) {
        vTaskDelay(pdMS_TO_TICKS(200));
        return PLAY_DONE;
    }
    if (s_p.info.frame_count <= 0) {
        unload_clip();
        return PLAY_DONE;
    }

    const int w = s_p.info.width;
    const int h = s_p.info.height;
    const int frames = s_p.info.frame_count;
    const int step = (WALK_SPEED_PX > 0) ? WALK_SPEED_PX : 1;
    const bool can_move = (w < LCD_H_RES);

    int x = (LCD_H_RES - w) / 2;
    int y = LCD_V_RES - h;
    if (x < 0) {
        x = 0;
    }
    if (y < 0) {
        y = 0;
    }
    s_p.x = (int16_t)x;
    s_p.y = (int16_t)y;

    int dir = +1;              /* +1 向右，-1 向左 */
    bool mirrored = false;
    int frame = 0;
    int prev_x = x;

    /* 中间点计数：起始就在中间，算第 1 次 */
    int passes = 1;
    const int start_sx = x + w / 2;
    int prev_sx = start_sx;

    display_fill(BG_COLOR);
    const int64_t start_us = esp_timer_get_time();

    TickType_t last = xTaskGetTickCount();
    const TickType_t period = pdMS_TO_TICKS(PLAYER_FRAME_MS > 0 ? PLAYER_FRAME_MS : 33);

    ESP_LOGI(TAG, "walk: %s -> %dx%d, %d frames, %d px/frame, passes=%d",
             path, w, h, frames, step, MOVE_N);

    for (;;) {
        const size_t pixels = (size_t)w * h;
        bool decoded = false;

        if (s_p.has_key) {
            if (esp_efc_dec_frame_with_alpha(s_p.dec, frame, s_p.fb) == ESP_EFC_OK) {
                const uint16_t *color = (const uint16_t *)s_p.fb;
                const uint8_t *alpha = s_p.fb + pixels * 2;
                for (size_t i = 0; i < pixels; i++) {
                    s_p.out[i] = display_color_fix(alpha[i] ? color[i] : BG_COLOR);
                }
                decoded = true;
            }
        } else {
            if (esp_efc_dec_frame(s_p.dec, frame, (uint16_t *)s_p.fb) == ESP_EFC_OK) {
                const uint16_t *color = (const uint16_t *)s_p.fb;
                for (size_t i = 0; i < pixels; i++) {
                    s_p.out[i] = display_color_fix(color[i]);
                }
                decoded = true;
            }
        }

        if (decoded) {
            if (mirrored) {
                mirror_sprite(s_p.out, w, h);
            }
            /* 只擦掉上一帧精灵离开后露出的窄缝（精灵矩形本身不透明，
             * 透明像素已合成成背景色），比整屏重绘快得多。 */
            if (prev_x < x) {
                erase_rect(prev_x, y, x - prev_x, h);
            } else if (prev_x > x) {
                erase_rect(x + w, y, prev_x - x, h);
            }
            display_draw_bitmap(x, y, w, h, s_p.out);
        }

        /* 移动 + 边界转身 */
        if (can_move) {
            int nx = x + dir * step;
            if (dir > 0 && nx + w >= LCD_H_RES) {
                nx = LCD_H_RES - w;
                dir = -1;
                mirrored = true;
            } else if (dir < 0 && nx <= 0) {
                nx = 0;
                dir = +1;
                mirrored = false;
            }
            prev_x = x;
            x = nx;
            s_p.x = (int16_t)x;

            /* 精灵中心经过起始中心点就记一次（起始那次已算第 1 次） */
            const int sx = x + w / 2;
            if ((prev_sx < start_sx && sx >= start_sx) ||
                (prev_sx > start_sx && sx <= start_sx)) {
                passes++;
                ESP_LOGI(TAG, "walk: pass center #%d", passes);
            }
            prev_sx = sx;

            if (passes >= MOVE_N) {
                ESP_LOGI(TAG, "walk: done (%d passes, %lld ms)", passes,
                         (long long)((esp_timer_get_time() - start_us) / 1000));
                break;
            }
        } else {
            prev_x = x;
            if ((esp_timer_get_time() - start_us) / 1000 >= MOVE_FALLBACK_MS) {
                ESP_LOGI(TAG, "walk: width>=screen, fallback timeout");
                break;
            }
        }

        btn_event_t ev = button_event();
        if (ev == BTN_SHORT) {
            unload_clip();
            return PLAY_SHORT;
        }
        if (ev == BTN_LONG) {
            unload_clip();
            return PLAY_LONG;
        }

        frame++;
        if (frame >= frames) {
            frame = 0;
        }
        vTaskDelayUntil(&last, period);
    }

    unload_clip();
    return PLAY_DONE;
}

/* ---------------- 主循环 ---------------- */
void player_show_no_file(void)
{
    display_fill(BG_COLOR);
    display_draw_text_center(LCD_V_RES / 2 - 24, "No File", 0xFFFF, BG_COLOR, 4);
    ESP_LOGW(TAG, "no .efc found on SD");
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void player_run(library_t *lib)
{
    if (!lib || lib->n_chars <= 0) {
        player_show_no_file();
        return;
    }

    memset(&s_p, 0, sizeof(s_p));
    s_p.lib = lib;
    s_p.char_idx = 0;
    button_init();
    next_operator(&s_p);          /* 干员池是空的，首次调用会洗牌 */

    for (;;) {
        const lib_char_t *c = &lib->chars[s_p.char_idx];

        if (s_p.order_pos >= s_p.order_len) {
            /* 这个干员的一轮动作播完了 */
            s_p.rounds++;
            if (lib->n_chars > 1 && s_p.rounds >= GROUPS_PER_CHAR) {
                next_operator(&s_p);   /* 播满 2 轮：换下一个干员 */
                continue;
            }
            shuffle_actions(&s_p);     /* 新一轮：动作池重置 */
        }

        const lib_action_t *act = &c->actions[s_p.order[s_p.order_pos]];
        ESP_LOGI(TAG, "action [%d/%d] %s (round %d)",
                 s_p.order_pos + 1, s_p.order_len, act->action, s_p.rounds + 1);

        play_result_t r = play_action(&s_p, act);
        if (r == PLAY_LONG) {
            next_operator(&s_p);       /* 长按：换下一个干员 */
        } else {
            /* PLAY_DONE / PLAY_SHORT：都推进到当前干员的下一个动作 */
            s_p.order_pos++;
        }
    }
}
