/**
 * @file library.c
 * @brief 扫描 /sdcard，建立角色/动作索引
 */
#include "library.h"
#include "board_config.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "lib";

static bool ends_with_efc(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".efc") == 0;
}

static bool is_hidden(const char *name)
{
    return name[0] == '.';
}

static lib_char_t *find_or_add_char(library_t *lib, const char *name)
{
    for (int i = 0; i < lib->n_chars; i++) {
        if (strcmp(lib->chars[i].name, name) == 0) {
            return &lib->chars[i];
        }
    }
    if (lib->n_chars >= LIB_MAX_CHARS) {
        ESP_LOGW(TAG, "too many characters, skip '%s'", name);
        return NULL;
    }
    lib_char_t *c = &lib->chars[lib->n_chars++];
    memset(c, 0, sizeof(*c));
    strlcpy(c->name, name, sizeof(c->name));
    return c;
}

static void add_action(lib_char_t *c, const char *action, const char *path)
{
    if (!c || c->n_actions >= LIB_MAX_ACTIONS) {
        return;
    }
    for (int i = 0; i < c->n_actions; i++) {
        if (strcmp(c->actions[i].action, action) == 0) {
            return;   /* 重名动作只留第一个 */
        }
    }
    lib_action_t *a = &c->actions[c->n_actions++];
    strlcpy(a->action, action, sizeof(a->action));
    strlcpy(a->path, path, sizeof(a->path));
}

static int cmp_action(const void *a, const void *b)
{
    return strcmp(((const lib_action_t *)a)->action, ((const lib_action_t *)b)->action);
}

static int cmp_char(const void *a, const void *b)
{
    return strcmp(((const lib_char_t *)a)->name, ((const lib_char_t *)b)->name);
}

/* 平铺文件名：<角色>__<动作>.efc */
static void add_flat_file(library_t *lib, const char *name)
{
    char buf[256];
    if (strlen(name) >= sizeof(buf)) {
        ESP_LOGW(TAG, "filename too long, skip");
        return;
    }
    strlcpy(buf, name, sizeof(buf));
    buf[strlen(buf) - 4] = '\0';          /* 去掉 .efc */

    char *sep = strstr(buf, FLAT_SEPARATOR);
    if (!sep) {
        ESP_LOGW(TAG, "skip '%s' (need <char>__<action>.efc)", name);
        return;
    }
    *sep = '\0';
    const char *chr_name = buf;
    const char *act_name = sep + strlen(FLAT_SEPARATOR);
    if (*chr_name == '\0' || *act_name == '\0') {
        ESP_LOGW(TAG, "skip '%s' (empty name)", name);
        return;
    }

    lib_char_t *c = find_or_add_char(lib, chr_name);
    if (!c) {
        return;
    }
    char path[LIB_PATH_LEN];
    int n = snprintf(path, sizeof(path), "%s/%s", SD_MOUNT_POINT, name);
    if (n < 0 || (size_t)n >= sizeof(path)) {
        ESP_LOGW(TAG, "path too long, skip '%s'", name);
        return;
    }
    add_action(c, act_name, path);
}

/* 目录形式：/sdcard/<角色>/<动作>.efc */
static void scan_char_dir(library_t *lib, const char *dir_name)
{
    char dir_path[LIB_PATH_LEN];
    int nlen = snprintf(dir_path, sizeof(dir_path), "%s/%s", SD_MOUNT_POINT, dir_name);
    if (nlen < 0 || (size_t)nlen >= sizeof(dir_path)) {
        return;
    }

    DIR *d = opendir(dir_path);
    if (!d) {
        return;
    }
    lib_char_t *c = NULL;
    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (e->d_name[0] == '.' || !ends_with_efc(e->d_name)) {
            continue;
        }
        if (!c) {
            c = find_or_add_char(lib, dir_name);
            if (!c) {
                break;
            }
        }
        char action[LIB_PATH_LEN];
        strlcpy(action, e->d_name, sizeof(action));
        action[strlen(action) - 4] = '\0';
        char path[LIB_PATH_LEN];
        int n = snprintf(path, sizeof(path), "%s/%s", dir_path, e->d_name);
        if (n < 0 || (size_t)n >= sizeof(path)) {
            ESP_LOGW(TAG, "path too long, skip '%s'", e->d_name);
            continue;
        }
        add_action(c, action, path);
    }
    closedir(d);

    if (!c) {
        ESP_LOGW(TAG, "dir '%s' has no .efc, ignored", dir_name);
    }
}

esp_err_t library_scan(library_t *lib)
{
    if (!lib) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(lib, 0, sizeof(*lib));

    lib->chars = heap_caps_malloc(LIB_MAX_CHARS * sizeof(lib_char_t),
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!lib->chars) {
        lib->chars = calloc(LIB_MAX_CHARS, sizeof(lib_char_t));
    }
    if (!lib->chars) {
        ESP_LOGE(TAG, "no memory for library index");
        return ESP_ERR_NO_MEM;
    }
    memset(lib->chars, 0, LIB_MAX_CHARS * sizeof(lib_char_t));

    DIR *d = opendir(SD_MOUNT_POINT);
    if (!d) {
        ESP_LOGE(TAG, "cannot open %s", SD_MOUNT_POINT);
        return ESP_FAIL;
    }

    struct dirent *e;
    while ((e = readdir(d)) != NULL) {
        if (is_hidden(e->d_name)) {
            continue;
        }
        char full[LIB_PATH_LEN];
        int n = snprintf(full, sizeof(full), "%s/%s", SD_MOUNT_POINT, e->d_name);
        if (n < 0 || (size_t)n >= sizeof(full)) {
            ESP_LOGW(TAG, "name too long, skip: %s", e->d_name);
            continue;
        }

        struct stat st;
        if (stat(full, &st) != 0) {
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            scan_char_dir(lib, e->d_name);
        } else if (S_ISREG(st.st_mode)) {
            if (ends_with_efc(e->d_name)) {
                add_flat_file(lib, e->d_name);
            } else {
                ESP_LOGI(TAG, "ignore file '%s'", e->d_name);
            }
        }
    }
    closedir(d);

    /* 稳定排序：角色按名字，动作按名字 */
    qsort(lib->chars, lib->n_chars, sizeof(lib_char_t), cmp_char);
    for (int i = 0; i < lib->n_chars; i++) {
        qsort(lib->chars[i].actions, lib->chars[i].n_actions, sizeof(lib_action_t), cmp_action);
    }

    ESP_LOGI(TAG, "found %d character(s)", lib->n_chars);
    return ESP_OK;
}

void library_free(library_t *lib)
{
    if (lib && lib->chars) {
        free(lib->chars);
        lib->chars = NULL;
        lib->n_chars = 0;
    }
}

void library_dump(const library_t *lib)
{
    if (!lib) {
        return;
    }
    for (int i = 0; i < lib->n_chars; i++) {
        ESP_LOGI(TAG, "[%d] %s (%d actions)", i, lib->chars[i].name, lib->chars[i].n_actions);
        for (int j = 0; j < lib->chars[i].n_actions; j++) {
            ESP_LOGI(TAG, "      - %s -> %s", lib->chars[i].actions[j].action, lib->chars[i].actions[j].path);
        }
    }
}
