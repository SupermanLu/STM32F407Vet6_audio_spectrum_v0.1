/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    audio.h
  * @brief   INMP441 + I2S2(DMA) 音频采集 / FFT 基频检测接口
  *
  * 硬件链路：
  *   INMP441 --(I2S, 24bit/32bit帧, 16kHz)--> STM32 I2S2_RX --> DMA1_Stream3
  *   --> i2s_buf[1024] (循环模式, 半/全传输中断)
  *
  * 数据格式约定：
  *   - 每个 32bit 帧只装 1 个声道采样，INMP441 的 L/R 脚决定数据落在
  *     左帧还是右帧，另一声道输出全 0（见 AUDIO_USE_LEFT_CHANNEL）。
  *   - 24bit 数据位于 32bit 帧的高 24 位，需 >>8 做 LSB 对齐
  *     （若实测数据在低 24 位，去掉该右移即可）。
  *
  * 架构约束（本项目硬性要求）：
  *   - DMA 半/全传输中断里【只置标志】，不做任何耗时计算；
  *   - FFT / 检峰等全部放在主循环 Audio_Task() 中完成；
  *   - 所有大数组均为静态/全局，严禁局部大数组（栈只有 8KB）。
  ******************************************************************************
  */
/* USER CODE END Header */

#ifndef __AUDIO_H
#define __AUDIO_H

#ifdef __cplusplus
extern "C" {
#endif

#include "stm32f4xx_hal.h"
#include "arm_math.h"

/* ======================= 可配置参数 ======================= */

/* I2S 采样率，必须与 i2s.c 中 MX_I2S2_Init 的 AudioFreq 保持一致！
 * 后续升到 48kHz 时：改这里 + 改 MX_I2S2_Init + 重算 PLLI2S 参数 */
#define AUDIO_FS                16000.0f

/* FFT 点数（2 的幂）。1024 点 @16kHz => 频率分辨率 15.625Hz，
 * 配合抛物线插值可达 ~1Hz 精度；一帧覆盖 64ms 音频。
 * 改为 512 可加快响应（分辨率 31.25Hz，精度下降） */
#define FFT_SIZE                1024

/* 音高搜索范围（Hz）。人声/大多数乐器基频在 50~4000Hz 内，
 * 缩小范围可避开低频隆隆噪声与高频谐波干扰 */
#define AUDIO_FREQ_MIN          50.0f
#define AUDIO_FREQ_MAX          4000.0f

/* INMP441 模块 L/R 脚接 GND => 数据在左声道（置 1）；
 * 接 VCC => 数据在右声道（置 0）。
 * 接错的现象：串口 level 一直是 -120dBFS 附近（读到的全是 0）*/
#define AUDIO_USE_LEFT_CHANNEL  1

/* 静音门限：RMS 低于该值认为没有有效声音（满幅 1.0 的 0.1% ≈ -60dBFS）*/
#define AUDIO_GATE_LEVEL        0.001f

/* 1 = 启动时通过串口打印第一帧 16 个原始 halfword，用于验证 I2S 帧结构：
 * 正常应为 [hi,lo, 00,00, hi,lo, 00,00, ...]（数据在左声道、对侧声道为 0）。
 * 调通后改 0 关闭 */
#define AUDIO_DUMP_RAW          1

/* I2S 24bit 数据在 32bit 帧里的位置：
 *   1 = 高 24 位（标准 I2S：数据在前、末尾补 8 个 0）
 *   0 = 低 24 位（LSB 对齐：开头补 8 个 0）
 * 先靠 scope.c 的 AC 耦合把波形拉回中间；若波形形状仍不对，切换这个再试 */
#define AUDIO_DATA_HIGH24      1

/* 调试统计（RMS/峰值）的串口打印间隔(ms)。
 * 半传输 62.5 次/秒，每次都打印会刷屏且 printf 阻塞主循环，
 * 默认 100ms 打一次；改成 0 则每次就绪都打印 */
#define AUDIO_STAT_PRINT_MS     100

/* 每半缓冲搬运的采样点数 = i2s_buf 半长(512 halfword) / 4 halfword每采样 */
#define AUDIO_BLOCK_SAMPLES     128

/* ======================= 对外接口 ======================= */

/* ---------------------------------------------------------------------------
 * I2S 24bit 数据解包（内联，零调用开销）
 *   每 2 个 uint16（共 32bit 帧）-> 1 个 int32 有符号采样值
 *   - I2S MSB first：先收到的高 16 位放在 p[0]
 *   - 24bit 数据位于 32bit 帧的高 24 位，低 8 位丢弃
 *   - (int32_t) 转换后算术右移 8 位 => 高 24 位自动符号扩展，保留符号位
 *     （arm-none-eabi-gcc 保证有符号 >> 为算术移位；可移植写法见 .c 中注释）
 * 用法：int32_t s = unpack(&i2s_buf[2 * i]);   其中 i = 0, 1, 2, ...
 * ------------------------------------------------------------------------- */
static inline int32_t unpack(const uint16_t *p)
{
  uint32_t w = ((uint32_t)p[0] << 16) | (uint32_t)p[1];
#if AUDIO_DATA_HIGH24
  /* 数据在高 24 位：转 int32 后算术右移 8 位，高位符号扩展 */
  return (int32_t)w >> 8;
#else
  /* 数据在低 24 位：先左移 8 位把数据挪到高位，再算术右移做符号扩展 */
  return (int32_t)(w << 8) >> 8;
#endif
}

/* DMA 目标缓冲区（1024 x uint16 = 512 个 32bit I2S 帧 = L/R 各 256 帧）。
 * 定义为全局变量，方便在调试器里直接观察 */
extern uint16_t i2s_buf[1024];

/* DMA 中断里置位的标志（主循环消费后清零）
 * 只用一个 uint8_t：用 bit 区分是哪个半区就绪，回调里仅做按位或，
 * 不做任何计算（IOR 语义：即使主循环没来得及消费，两次中断不会互相覆盖）
 *   bit0 = 前半帧 i2s_buf[0..511]   就绪（半传输中断 HT）
 *   bit1 = 后半帧 i2s_buf[512..1023] 就绪（全传输中断 TC）*/
extern volatile uint8_t data_ready;
#define DATA_READY_HALF      0x01u
#define DATA_READY_FULL      0x02u

extern volatile uint32_t audio_err_cnt;   /* I2S 错误计数（溢出等），调试用 */

/* 检测结果（主循环写入，LCD/串口读取）*/
extern volatile float    audio_freq;      /* 基频 (Hz)，0 表示无效 */
extern char              audio_note[6];   /* 音名，如 "A4" "C#5"，无效时为 "--" */
extern volatile float    audio_cents;     /* 与最近半音的音分偏差，正=偏高 */
extern volatile float    audio_level;     /* RMS 电平（线性，满幅 = 1.0）*/
extern volatile float    audio_level_db;  /* RMS 电平 (dBFS) */
extern volatile uint8_t  audio_valid;     /* 1 = 检出有效音高 */

/* 初始化 Hann 窗 + RFFT 实例，并启动 I2S2 DMA 循环接收。
 * 必须在 MX_I2S2_Init() 之后调用 */
void Audio_Init(void);

/* 主循环/RTOS 任务里反复调用：消费 DMA 标志，攒满一帧做 FFT 与检峰。
 * 单次耗时约 1~2ms（1024 点 RFFT），远小于 16ms 的半缓冲周期 */
void Audio_Task(void);

/* 调试用：对一段 DMA 半帧做 unpack 统计，算 RMS 与峰值并按节流打印。
 * seg       : 半帧起点（i2s_buf 或 &i2s_buf[512]）
 * halfwords : 该半帧的 uint16 个数（512）
 * 说明：这里对全部 256 个 32bit 帧逐一解包（含对侧声道的 0 帧），
 *       因此 RMS 约为真实声道 RMS 的 1/sqrt(2)（-3dB），峰值不受影响 */
void Audio_Stat(const uint16_t *seg, uint32_t halfwords);

/* 后续 LCD 画频谱/瀑布图用：取幅度谱（长度 FFT_SIZE/2+1）*/
const float32_t *Audio_GetMag(void);
uint32_t Audio_GetMagBins(void);

/* LCD 画波形（示波器）用：取最新 n 个左声道采样（24bit 原值，未归一化），
 * 按时间从旧到新写入 dst。n 最大 SCOPE_LEN。
 * 480 点 = 30ms 音频，横屏 480 列一个采样一列 */
#define SCOPE_LEN              480
void Audio_ScopeSnapshot(int32_t *dst, uint32_t n);

#ifdef __cplusplus
}
#endif

#endif /* __AUDIO_H */
