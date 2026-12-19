/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    speaker.h
  * @brief   跟音器：用 TIM4_CH1 (PB6) PWM 输出检测到的音高，经 RC 注入 8002A 功放
  *
  * 硬件接法（天问 ASRPRO / 天问51 板载 8002A）：
  *   STM32 PB6 (TIM4_CH1 PWM) ──[10k~22k 电阻]──[100nF 电容]──> HPOUT 节点
  *   STM32 GND ── 天问板 GND（必须共地）
  *   8002A 输入级：HPOUT -> C10 100nF -> R5 2.7K -> IN-(pin4)，R6 22K 反馈，增益约 8 倍
  *   串联电阻用于衰减（PWM 是 3.3V 方波，直接注入会太响/削顶）
  *
  * 功能：检测到有效音高时，PWM 频率跟随 audio_freq；静音时自动关断
  ******************************************************************************
  */
/* USER CODE END Header */

#ifndef __SPEAKER_H
#define __SPEAKER_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* 跟音开关：1 = 检测到音高就让喇叭跟着响；0 = 不输出（静音调试用）*/
#define SPEAKER_ENABLE      1

/* 1 = 只在检测到有效音高时发声（静音自动停）；0 = 保持最后音高 */
#define SPEAKER_ONLY_WHEN_VALID  1

/* ---- 防"静音乱响噪音"的触发条件 ---- */
/* 只有电平高于此 dBFS 才驱动喇叭。底噪约 -61~-66dBFS，口哨/说话 -45~-55dB。
 * 取 -55 卡在底噪和有效声音之间（太吵乱响就调高到 -50，说话不响就调低到 -58）*/
#define SPEAKER_MIN_DB          (-55.0f)

/* 同一频率的容差：±6% 或 ±12Hz（取较大值）。
 * 低频语音基频 100~300Hz，FFT 分辨率 15.6Hz/bin，±3% 只有 ±4.5Hz 太严，
 * 正常说话永远凑不满确认次数 -> 用 6% / 12Hz 兼容语音的抖动。
 * 高音（1kHz）容差 ±60Hz 也够用，不会误触发随机噪声 */
#define SPEAKER_TOL_PCT         0.06f
#define SPEAKER_TOL_MIN_HZ      12.0f

/* 同一频率（容差内）连续确认次数才输出，防止音高抖动乱跳 */
#define SPEAKER_STABLE_N        2

/* Speaker_Task 的节流间隔（ms）：越小响应越快。
 * 之前 80ms + 确认 2 次 = 至少 160ms 延迟；改 20ms 后约 40ms 出音 */
#define SPEAKER_TASK_MS         20

/* 自激保护：喇叭声被麦克风收回去会形成声学正反馈，导致咳嗽一声后某个音
 * 一直响个不停（像蜂鸣器）。同一音连续播放超过该时间(ms)就强制静音，
 * 并且要等环境安静下来才允许再次触发。0 = 关闭该保护；调大能容忍更长的持续音 */
#define SPEAKER_MAX_MS          1500u

/* 初始化 TIM4_CH1 PWM（PB6），默认静音输出 */
void Speaker_Init(void);

/* 主循环反复调用：按 audio_freq 更新 PWM 频率（内部 80ms 节流）*/
void Speaker_Task(void);

/* 直接设置输出频率（Hz）；hz <= 0 表示静音 */
void Speaker_SetFreq(float hz);

#ifdef __cplusplus
}
#endif

#endif /* __SPEAKER_H */
