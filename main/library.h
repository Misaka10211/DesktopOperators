/**
 * @file library.h
 * @brief 扫描 SD 卡，建立「角色 -> 动作」索引
 *
 * 目录形式（推荐）: /sdcard/<角色名>/<动作名>.efc
 * 平铺形式        : /sdcard/<角色名>__<动作名>.efc
 * 其它文件（.pdf、.txt…）一律忽略；没有 .efc 的目录整目录忽略。
 */
#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LIB_MAX_CHARS     16
#define LIB_MAX_ACTIONS   16
#define LIB_NAME_LEN      64
#define LIB_ACTION_LEN    64
#define LIB_PATH_LEN      320

typedef struct {
    char action[LIB_ACTION_LEN];
    char path[LIB_PATH_LEN];
} lib_action_t;

typedef struct {
    char         name[LIB_NAME_LEN];
    int          n_actions;
    lib_action_t actions[LIB_MAX_ACTIONS];
} lib_char_t;

typedef struct {
    int         n_chars;
    lib_char_t *chars;     /* 堆（优先 PSRAM）分配，LIB_MAX_CHARS 项 */
} library_t;

/** 扫描 SD 卡。成功返回 ESP_OK；卡里没有 .efc 时 n_chars = 0 也算成功。 */
esp_err_t library_scan(library_t *lib);

void library_free(library_t *lib);

/** 打印索引（调试用） */
void library_dump(const library_t *lib);

#ifdef __cplusplus
}
#endif
