/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    voice.h
  * @brief   语音录放（PWM 音频 DAC）：用 TIM4_CH1(PB6) PWM + DMA 播放 8kHz 语音
  *
  * 原理：TIM4 产生 128kHz 载波 PWM，DMA 在每个 PWM 周期(update 事件)把下一个
  *       采样对应的 CCR1 写入 → 经过外部 RC 低通(推荐 470Ω+100nF)得到模拟波形
  *       → 经 104 隔直电容 → 8002A 功放 → 喇叭。
  *
  * 接线（把原来的"跟音器"100k 串阻改成 RC 低通）：
  *   PB6 ──[R1 470Ω 或 1kΩ]──┬──[C2 104 隔直]── HPOUT(8002A 输入)
  *                           │
  *                        [C1 104]  ← 新增
  *                           │
  *                          GND
  *   R1*C1: 470Ω*100nF≈3.4kHz 截止（推荐）；1kΩ*100nF≈1.6kHz（偏闷）
  *
  * 使用：上电后延迟 0.8s 自动录 3 秒 → 自动回放 3 秒 → 结束（按复位键可再来一次）
  ******************************************************************************
  */
/* USER CODE END Header */

#ifndef __VOICE_H
#define __VOICE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* ======================= 参数 ======================= */
#define VOICE_SR            8000u                 /* 采样率 Hz */
#define VOICE_SECONDS       3u                    /* 录音时长(秒) */
#define VOICE_SAMPLES       (VOICE_SR * VOICE_SECONDS)   /* 24000 采样 = 48KB */

/* 状态值（同时供 LCD 文字显示用）*/
#define VOICE_STATE_IDLE    0u
#define VOICE_STATE_REC     1u
#define VOICE_STATE_PLAY    2u

/* 上电后延迟多少毫秒开始录音（让用户看清 LCD 上的 REC 再开口）*/
#define VOICE_START_DELAY_MS   800u

/* ======================= 对外接口 ======================= */
void Voice_Init(void);          /* 初始化 DMA/TIM4 音频输出，进入待录音 */

void Voice_Task(void);          /* 主循环调用：状态机（录→放→结束）*/

/* audio.c 的 Audio_Feed 每处理 1 个 16kHz 采样调用一次（内部只在录音时干活，
 * 16k→8k 下采样 + 存 16bit PCM）*/
void Voice_InputSample(int32_t v24);

uint8_t Voice_GetState(void);   /* VOICE_STATE_xxx，供 LCD/喇叭模块查询 */

void Voice_StartRecord(void);   /* 手动触发：开始录 3 秒 */
void Voice_StartPlay(void);     /* 手动触发：播放已录内容 */

#ifdef __cplusplus
}
#endif

#endif /* __VOICE_H */
