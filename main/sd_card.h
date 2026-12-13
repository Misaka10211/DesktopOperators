/**
 * @file sd_card.h
 * @brief microSD（SPI3）初始化与挂载
 */
#pragma once

#include "esp_err.h"
#include "sdmmc_cmd.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 只初始化 SD 卡（不挂载 FAT）。用于 USB MSC 模式：把裸扇区交给主机。
 * @param out_card 返回卡句柄
 */
esp_err_t sd_card_init_only(sdmmc_card_t **out_card);

/**
 * @brief 初始化并挂载 FAT 到 SD_MOUNT_POINT。用于显示模式读文件。
 */
esp_err_t sd_card_mount(void);

/** @brief 卡是否已初始化 */
bool sd_card_is_ready(void);

/** @brief 最近一次错误信息（给 UI 用） */
const char *sd_card_last_error(void);

#ifdef __cplusplus
}
#endif
