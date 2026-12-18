/**
 * @file player.h
 * @brief EFC 播放器（干员/动作随机抽取状态机 + 行走模式）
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
 * 规则（正式版）：
 *  - 干员（SD 卡上含 .efc 的文件夹）不放回随机抽取，抽完一轮再重置
 *  - 每个干员的动作不放回随机抽取，全部播完算一轮；播满 GROUPS_PER_CHAR 轮换干员
 *  - 普通动作播放 random(EFC_T_MIN, EFC_T_MAX) 秒，到点后等本轮播完再换下一个
 *  - Interact 只播一轮就换下一个
 *  - Move 进入行走模式，经过屏幕中间点第 MOVE_N 次后结束
 *  - 短按 GPIO1：立刻终止当前素材，抽当前干员的下一个动作
 *  - 长按 GPIO1（>=3s）：立刻终止当前素材，抽下一个干员
 */
void player_run(library_t *lib);

/** 只显示 "No File" 并停住（卡里没有任何 .efc 时用） */
void player_show_no_file(void);

#ifdef __cplusplus
}
#endif
