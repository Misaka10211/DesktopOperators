/**
 * @file player.h
 * @brief EFC 播放器（含动作轮换 / 角色切换状态机）
 */
#pragma once

#include "esp_err.h"
#include "library.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 启动播放（阻塞，不返回）
 *
 * 规则（按需求）：
 *  - 同一角色：随机抽动作，不重复；全部做完算一组，下一组重新随机
 *  - 播放 GROUPS_PER_CHAR 组后换下一个角色
 *  - 中途按 GPIO1 立刻换下一个角色（只有 1 个角色时重播当前角色）
 */
void player_run(library_t *lib);

/**
 * @brief 行走模式（例如 /sdcard/<角色名>/Move.efc）
 *
 * 初始在底部正中，每帧右移 WALK_SPEED_PX 像素；碰到左右边缘时
 * 把精灵像素水平镜像（转身）。短按按键回到普通播放。
 *
 * @return true = 跑过并被按键打断；false = Move.efc 不存在/加载失败
 */
bool player_run_walk(const char *path);

/** 只显示 "No Data" 并停住（卡里没有素材时用） */
void player_show_no_data(void);

#ifdef __cplusplus
}
#endif
