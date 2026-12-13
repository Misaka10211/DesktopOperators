/**
 * @file usb_mode.h
 * @brief USB 大容量存储模式（把 SD 卡裸扇区暴露给主机）
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/** 进入 USB MSC 模式：不挂载 FAT，直接把卡交给主机；不返回。 */
void usb_msc_run(void);

#ifdef __cplusplus
}
#endif
