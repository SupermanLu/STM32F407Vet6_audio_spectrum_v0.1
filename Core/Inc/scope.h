/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    scope.h
  * @brief   LCD 波形显示（示波器风格）：把麦克风采集的音频画成实时波形
  *
  * 屏幕：ILI9488 3.5" SPI TFT，横屏 480x320（USE_HORIZONTAL=1，见 BSP/LCD/lcd.h）
  * 布局：
  *   y   0~23   标题条（深蓝）
  *   y  24~26   分隔线
  *   y  28~29   波形窗口上边框
  *   y  30~179  波形区（150 行，480 列 = 480 采样 = 30ms 音频，1 采样 1 列）
  *   y 180~181  波形窗口下边框
  *   y 198~211  电平条（RMS，-60~0 dBFS）
  *
  * 刷新策略（关键，保证不饿死音频通路）：
  *   每帧只重画波形区，且一次 Scope_Task() 只推送 1 行（约 0.5ms），
  *   150 行/帧由主循环分 150 次完成；音频半缓冲标志最长被推迟 0.5ms，
  *   远小于 16ms 的 deadline。绝不在此处整帧阻塞。
  ******************************************************************************
  */
/* USER CODE END Header */

#ifndef __SCOPE_H
#define __SCOPE_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"

/* ======================= 布局（横屏 480x320 屏幕坐标）======================= */
#define SCOPE_W            480    /* 屏幕宽 */
#define SCOPE_H            320    /* 屏幕高 */

#define SCOPE_WIN_Y0       30     /* 波形区第一行的屏幕 y 坐标 */
#define SCOPE_WAVE_H       150    /* 波形区高度（行）*/

#define SCOPE_BAR_X0       20     /* 电平条左上角 x */
#define SCOPE_BAR_Y0       200    /* 电平条左上角 y */
#define SCOPE_BAR_W        440    /* 电平条宽 */
#define SCOPE_BAR_H        10     /* 电平条高 */

/* ======================= 可调参数 ======================= */
/* 显示模式：
 *   0 = 时域波形（示波器：横轴时间、纵轴幅度）
 *   1 = 频谱柱状图（横轴频率、纵轴能量，像音频均衡器，声音直观）← 默认 */
#define SCOPE_MODE          1

/* 帧间隔(ms)：一帧 150 行约 70~90ms 推完（SPI 21MHz），这里兜底节流 */
#define SCOPE_FRAME_MS      40

/* 1 = 自动增益：按当前信号峰值平滑调整缩放，弱信号也满幅显示（好看）；
 * 0 = 固定增益：满幅信号刚好铺满窗口，显示真实相对幅度 */
#define SCOPE_AUTO_GAIN     1

/* 静音门限（24bit 原值）：峰值低于它认为没有声音，画成贴中心的平直线，
 * 不再把底噪放大成满屏乱跳。INMP441 底噪峰值约 2~3 万，正常说话峰值几十万以上。
 * 若发现说话时波形不显示，把门限调小（如 20000） */
#define SCOPE_NOISE_GATE    60000

/* 频谱显示参数（SCOPE_MODE=1 时有效）*/
#define SCOPE_SPEC_BARS     80      /* 柱子数量（480px / 80 = 每根 6px）*/
#define SCOPE_SPEC_FMAX     4000.0f /* 横轴上限 Hz（16kHz 采样，Nyquist 8kHz）*/
/* 柱高刻度（dBFS，满幅正弦 = 0dB）：低于 DB_MIN 高度为 0，高于 DB_MAX 满高。
 * 底噪在 -80dB 左右，正常说话/口哨 -60~-10dB */
#define SCOPE_SPEC_DB_MIN   (-80.0f)
#define SCOPE_SPEC_DB_MAX   (-10.0f)

/* ======================= 对外接口 ======================= */
/* 初始化背光 PWM + LCD + 静态界面（内部有约 200ms 延时，仅在启动时调用一次）*/
void Scope_Init(void);

/* 主循环反复调用：非阻塞，每次只推进一行波形的推送 */
void Scope_Task(void);

#ifdef __cplusplus
}
#endif

#endif /* __SCOPE_H */
