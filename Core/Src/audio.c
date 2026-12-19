/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    audio.c
  * @brief   INMP441 I2S2 DMA 采集 + CMSIS-DSP RFFT 基频/音高检测
  *
  * 处理链路（每帧 1024 点 @16kHz，帧长 64ms）：
  *   DMA 半/全中断 -> 仅对 data_ready 按位置 1（回调内零运算）
  *        |
  *        v  [主循环 Audio_Task]
  *   Audio_Stat   : unpack 解包 -> RMS/峰值（调试验证采集，节流打印）
  *   Audio_Feed   : 24bit 定点 -> float(-1~1)，送入 FFT 帧累积
  *   Audio_Process: 去直流 -> Hann 窗 -> arm_rfft_fast_f32
  *                  -> arm_cmplx_mag_f32 -> 检峰(含谐波修正)
  *                  -> 抛物线插值 -> 频率 -> 音名/音分
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "audio.h"
#include "i2s.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* USER CODE BEGIN 0 */

/* ---------------------------------------------------------------------------
 * DMA 缓冲区与中断标志
 * ------------------------------------------------------------------------- */
uint16_t i2s_buf[1024];                 /* DMA 循环写，主循环只读 */

/* 单一数据就绪标志：回调里只按位置 1，主循环读走并清零。
 * 用 |= 而不是 = ：即使主循环没来得及消费，两次中断不会互相覆盖 */
volatile uint8_t data_ready = 0;
volatile uint32_t audio_err_cnt = 0;    /* I2S 错误计数 */

/* ---------------------------------------------------------------------------
 * 静态处理缓冲区
 * 全部放静态区：fft_in/fft_out/mag/hann 共约 18KB，
 * 若放局部变量会直接爆栈（栈仅 8KB）。
 * ------------------------------------------------------------------------- */
static float32_t fft_in[FFT_SIZE];           /* 时域帧（去直流+加窗后即 FFT 输入）*/
static float32_t fft_out[FFT_SIZE * 2];      /* RFFT 输出：N/2+1 个复数 */
static float32_t mag[FFT_SIZE / 2 + 1];      /* 幅度谱，LCD 频谱也用这块 */
static float32_t hann[FFT_SIZE];             /* Hann 窗系数表 */

static arm_rfft_fast_instance_f32 rfft_inst; /* RFFT 实例（含旋转因子表指针）*/

static uint32_t wr_idx = 0;                  /* fft_in 写指针 */
static volatile uint8_t fft_ready_flag = 0;  /* 攒满一帧，待主循环处理 */

/* LCD 波形显示用环形缓冲：始终保存最新 SCOPE_LEN 个采样（320 个 = 20ms 音频，
 * 正好铺满 320px 宽的屏幕，1 采样对应 1 列）*/
static int32_t  scope_buf[SCOPE_LEN];
static uint32_t scope_wr = 0;

static float     sum_sq  = 0.0f;             /* 帧内平方和（算 RMS）*/
static uint32_t  sum_cnt = 0;

/* 检测结果 */
volatile float   audio_freq     = 0.0f;
char             audio_note[6]  = "--";
volatile float   audio_cents    = 0.0f;
volatile float   audio_level    = 0.0f;
volatile float   audio_level_db = -120.0f;
volatile uint8_t audio_valid    = 0;

/* ---------------------------------------------------------------------------
 * DMA 中断回调：只置标志，不做任何计算（I2S 中断上下文）
 * 注意 1：STM32F4 HAL 的回调名是 RxHalfCpltCallback / RxCpltCallback
 *         （"Cplt" 不是 "Complete"，F4 HAL 特有拼写，写错会被静默链接到
 *          HAL 里的 weak 空实现，标志永远不置位 —— 典型坑）
 * 注意 2：用 |= 置位，保证 HT/TC 连续到来时不丢事件
 * ------------------------------------------------------------------------- */
void HAL_I2S_RxHalfCpltCallback(I2S_HandleTypeDef *hi2s)
{
  if (hi2s->Instance == SPI2)
  {
    data_ready |= DATA_READY_HALF;   /* 前半缓冲 i2s_buf[0..511] 就绪 */
  }
}

void HAL_I2S_RxCpltCallback(I2S_HandleTypeDef *hi2s)
{
  if (hi2s->Instance == SPI2)
  {
    data_ready |= DATA_READY_FULL;   /* 后半缓冲 i2s_buf[512..1023] 就绪 */
  }
}

void HAL_I2S_ErrorCallback(I2S_HandleTypeDef *hi2s)
{
  if (hi2s->Instance == SPI2)
  {
    audio_err_cnt++;       /* 溢出/帧错误等，正常应恒为 0 */
  }
}

/* ---------------------------------------------------------------------------
 * 把一段 DMA 缓冲（halfword 数组）换算成浮点采样并写入 fft_in
 * buf       : 指向 i2s_buf 的半区起点
 * halfwords : 该半区的 halfword 数（512）
 *
 * 一个声道采样占 4 个 halfword = 2 个 32bit 帧（左帧 + 右帧），
 * INMP441 只在选中的声道帧里放数据，另一帧为 0。
 * ------------------------------------------------------------------------- */
static void Audio_Feed(const uint16_t *buf, uint32_t halfwords)
{
  for (uint32_t i = 0; i + 3 < halfwords; i += 4)
  {
    /* 左声道帧在 (0,1)，右声道帧在 (2,3) */
    const uint16_t *q = buf + i + (AUDIO_USE_LEFT_CHANNEL ? 0 : 2);

    /* 统一用 audio.h 的 unpack()：
     *   (int32_t)w >> 8 —— 先转有符号再算术右移，负数才有符号扩展。
     * 绝不能写成 (int32_t)(w >> 8)：那是先做无符号右移，结果永远是非负数，
     * 负采样会被当成 1600 万的大正数，波形就变成满屏乱跳的噪声。 */
    int32_t v = unpack(q);

    /* 归一到 ±1.0（24bit 满幅 2^23）*/
    float x = (float)v / 8388608.0f;

    /* 同时存入 LCD 波形环形缓冲（保留 24bit 原值，显示时再缩放）*/
    scope_buf[scope_wr] = v;
    if (++scope_wr >= SCOPE_LEN)
    {
      scope_wr = 0;
    }

    fft_in[wr_idx++] = x;
    if (wr_idx >= FFT_SIZE)
    {
      wr_idx = 0;
      fft_ready_flag = 1;   /* 攒满一帧，通知主循环 */
    }

    sum_sq += x * x;        /* RMS 统计（与加窗无关，用时域原始值）*/
    sum_cnt++;
  }
}

/* ---------------------------------------------------------------------------
 * 调试统计：对一段 DMA 半帧解包，计算 RMS 与峰值并打印
 * （验证"麦克风是否真的采到了声音"用，不参与 FFT 管线）
 *
 * 每 2 个 uint16 = 1 个 32bit 帧 -> unpack() -> 1 个 int32 采样，
 * 半帧 512 个 halfword 共 256 个采样。
 * 注意：这里对全部 256 帧（含对侧声道的 0 帧）做统计，
 *       若 L/R 接地（数据在左声道），RMS 约为真实值的 1/sqrt(2)，
 *       即读数比实际声道 RMS 低 3dB，属正常现象；峰值不受影响。
 *       想只要真实声道：把循环步长由 2 个 uint16 改为 4 个（跳过一个声道帧）。
 * ------------------------------------------------------------------------- */
void Audio_Stat(const uint16_t *seg, uint32_t halfwords)
{
  uint32_t n = halfwords / 2u;          /* 半帧采样数：512/2 = 256 */
  uint64_t sum_sq = 0u;                 /* 平方和：24bit^2 * 256 会爆 int32，必须 64 位 */
  int32_t  peak = 0;

  for (uint32_t i = 0; i < n; i++)
  {
    int32_t s = unpack(seg + 2u * i);
    sum_sq += (uint64_t)((int64_t)s * s);   /* 先转 int64 再乘，避免 int32 溢出 */
    int32_t a = (s < 0) ? -s : s;           /* 24bit 值取反不会溢出 */
    if (a > peak)
    {
      peak = a;
    }
  }

  float rms = sqrtf((float)sum_sq / (float)n);

  /* 打印节流：半传输 62.5 次/秒，每次全打会刷屏，且 printf 阻塞
   * 主循环约 4ms/行。默认 100ms 打一次；AUDIO_STAT_PRINT_MS 设 0 则每次全打 */
  static uint32_t last = 0;
  uint32_t now = HAL_GetTick();
  if ((uint32_t)(now - last) < (uint32_t)AUDIO_STAT_PRINT_MS)
  {
    return;
  }
  last = now;

  /* 峰值占满幅的百分比（满幅 2^23 = 8388608），快速判断电平是否合理 */
  uint32_t peak_pct = (uint32_t)(((uint64_t)peak * 100u) / 8388608u);

  printf("stat: rms=%7ld  peak=%8ld  peak=%2lu%% FS\r\n",
         (long)rms, (long)peak, (unsigned long)peak_pct);
}

/* ---------------------------------------------------------------------------
 * 频率 -> 音名 + 音分偏差（十二平均律，A4 = 440Hz）
 * ------------------------------------------------------------------------- */
static void freq_to_note(float freq, char *name, volatile float *cents)
{
  static const char base[] = "C C#D D#E F F#G G#A A#B";  /* 每个音占 2 字符 */

  if (freq < AUDIO_FREQ_MIN)
  {
    name[0] = '-'; name[1] = '-'; name[2] = '\0';
    *cents = 0.0f;
    return;
  }

  /* MIDI 号：69 = A4 */
  float midi = 69.0f + 12.0f * log2f(freq / 440.0f);
  int   m    = (int)(midi >= 0.0f ? midi + 0.5f : midi - 0.5f);  /* 四舍五入 */

  /* 与最近半音的音分偏差（1 半音 = 100 音分）*/
  float ideal  = 440.0f * powf(2.0f, ((float)m - 69.0f) / 12.0f);
  *cents = 1200.0f * log2f(freq / ideal);

  int pc  = m % 12;              /* 0 = C */
  if (pc < 0) pc += 12;
  int oct = m / 12 - 1;          /* MIDI 60 = C4 */

  uint32_t n = 0;
  name[n++] = base[pc * 2];
  if (base[pc * 2 + 1] != ' ')
  {
    name[n++] = base[pc * 2 + 1];   /* 升号 */
  }
  if (oct >= 0 && oct <= 9)
  {
    name[n++] = (char)('0' + oct);
  }
  name[n] = '\0';
}

/* ---------------------------------------------------------------------------
 * 一帧数据处理：去直流 -> Hann 窗 -> RFFT -> 幅度谱 -> 检峰 -> 音高
 * ------------------------------------------------------------------------- */
static void Audio_Process(void)
{
  /* ---- 1. 时域电平（用加窗前的原始数据）---- */
  float rms = (sum_cnt > 0) ? sqrtf(sum_sq / (float)sum_cnt) : 0.0f;
  sum_sq  = 0.0f;
  sum_cnt = 0;
  audio_level    = rms;
  audio_level_db = 20.0f * log10f(rms + 1e-12f);

  /* ---- 2. 去直流（INMP441 有固定直流偏置，不去会糊在 bin0/bin1）---- */
  float mean = 0.0f;
  arm_mean_f32(fft_in, FFT_SIZE, &mean);
  arm_offset_f32(fft_in, -mean, fft_in, FFT_SIZE);

  /* ---- 3. Hann 窗：抑制频谱泄漏，保证抛物线插值精度 ---- */
  arm_mult_f32(fft_in, hann, fft_in, FFT_SIZE);

  /* ---- 4. 实数 FFT：输出 N/2+1 个复数（实部/虚部交错）---- */
  arm_rfft_fast_f32(&rfft_inst, fft_in, fft_out, 0);
  arm_cmplx_mag_f32(fft_out, mag, FFT_SIZE / 2 + 1);

  /* ---- 5. 峰值搜索：跳过 bin0/1（直流），限制在音高搜索范围内 ---- */
  uint32_t bin_min = (uint32_t)(AUDIO_FREQ_MIN * FFT_SIZE / AUDIO_FS);
  uint32_t bin_max = (uint32_t)(AUDIO_FREQ_MAX * FFT_SIZE / AUDIO_FS);
  if (bin_min < 2)                bin_min = 2;
  if (bin_max > FFT_SIZE / 2 - 1) bin_max = FFT_SIZE / 2 - 1;

  float    max_val = 0.0f;
  uint32_t max_idx = 0;
  arm_max_f32(&mag[bin_min], bin_max - bin_min + 1, &max_val, &max_idx);
  uint32_t k = bin_min + max_idx;   /* 最强分量的 bin */

  /* ---- 6. 谐波修正：防止把 2/3/4 次谐波当成基频（高八度误判的经典坑）
   * 若 k/2、k/3、k/4 处存在明显的局部峰（> 最强峰的 25%），
   * 说明最强峰可能是谐波，取更低的那个峰作为基频。
   * 例：440Hz 基频 + 880Hz 谐波更强时，k=880，检查 k/2=440 成立 => 取 440 */
  uint32_t fund = k;
  for (uint32_t div = 2; div <= 4; div++)
  {
    uint32_t b = k / div;
    if (b < bin_min + 1 || b >= bin_max)
    {
      continue;
    }
    if (mag[b] > 0.25f * max_val &&
        mag[b] > mag[b - 1] && mag[b] >= mag[b + 1])
    {
      fund = b;
    }
  }

  /* ---- 7. 抛物线插值：用峰顶左右邻点把 bin 精度提高到亚 bin 级
   * （Hann 窗下对数谱更准，这里用幅度谱已足够）---- */
  float a = mag[fund - 1];
  float b = mag[fund];
  float c = mag[fund + 1];
  float denom = a - 2.0f * b + c;
  float delta = 0.0f;
  if (fabsf(denom) > 1e-12f)
  {
    delta = 0.5f * (a - c) / denom;
    if (delta >  0.5f) delta =  0.5f;
    if (delta < -0.5f) delta = -0.5f;
  }
  float freq = ((float)fund + delta) * AUDIO_FS / (float)FFT_SIZE;

  /* ---- 8. 静音门限 + 输出 ---- */
  if (audio_level < AUDIO_GATE_LEVEL)
  {
    audio_valid = 0;
    audio_freq  = 0.0f;
    strcpy(audio_note, "--");
    audio_cents = 0.0f;
  }
  else
  {
    audio_valid = 1;
    audio_freq  = freq;
    freq_to_note(freq, audio_note, &audio_cents);
  }
}

/* ---------------------------------------------------------------------------
 * 对外接口
 * ------------------------------------------------------------------------- */
void Audio_Init(void)
{
  /* Hann 窗：w[n] = 0.5 - 0.5*cos(2*pi*n/(N-1)) */
  const float two_pi = 6.283185307179586f;
  for (uint32_t i = 0; i < FFT_SIZE; i++)
  {
    hann[i] = 0.5f - 0.5f * cosf(two_pi * (float)i / (float)(FFT_SIZE - 1));
  }

  /* RFFT 实例初始化（内部按 fftLen 绑定旋转因子表）*/
  if (arm_rfft_fast_init_f32(&rfft_inst, FFT_SIZE) != ARM_MATH_SUCCESS)
  {
    Error_Handler();
  }

  /* 启动 I2S2 DMA 循环接收：半/全传输中断 -> HAL_I2S_RxHalf/CompleteCallback。
   * 【重要】24bit 格式下 HAL 的 Size 参数是"24bit 采样数"，内部会 Size<<1 转成
   *         halfword 数交给 DMA（见 stm32f4xx_hal_i2s.c: RxXferSize = Size << 1）。
   *         i2s_buf[1024] = 1024 halfword = 512 个 24bit 帧 → 必须传 512！
   *         传 1024 会让 DMA 实际搬 2048 halfword(4096B)，越界覆盖后面所有变量
   *         （rowbuf/htim4 等），第一次用 htim4 就 HardFault 卡死。*/
  if (HAL_I2S_Receive_DMA(&hi2s2, i2s_buf, 512) != HAL_OK)
  {
    Error_Handler();
  }

#if AUDIO_DUMP_RAW
  /* ---- 启动自检：打印第一帧的 16 个原始 halfword（有串口就能看）----
   * 正常图案（L/R=GND，数据在左声道）：
   *   [hi,lo, 00,00, hi,lo, 00,00, ...]
   *   即每 4 个 halfword 一组：前 2 个是 24bit 数据（高位先到），
   *   后 2 个是对侧声道（INMP441 输出全 0）。
   * 异常图案对照：
   *   [00,00, hi,lo, ...] -> DMA 起始相位差一帧，抽取要整体挪一组
   *   全 00               -> 读到了对侧声道（L/R 接反，AUDIO_USE_LEFT_CHANNEL 改 0）
   *   全乱/无规律         -> 接线/供电/L-R 悬空问题
   */
  {
    uint32_t t0 = HAL_GetTick();
    while ((data_ready & (DATA_READY_HALF | DATA_READY_FULL)) == 0u)
    {
      if ((uint32_t)(HAL_GetTick() - t0) > 100u)
      {
        break;                          /* 100ms 还没数据：DMA/时钟有问题 */
      }
    }
    uint8_t rdy = data_ready;
    data_ready = 0u;                    /* 启动阶段独占消费，无竞态 */

    if (rdy != 0u)
    {
      printf("i2s raw dump (16 halfwords, expect [hi,lo,00,00,...]):\r\n");
      for (uint32_t i = 0; i < 16; i++)
      {
        printf("  [%2u]=0x%04X\r\n", (unsigned)i, (unsigned)i2s_buf[i]);
      }
    }
    else
    {
      printf("i2s raw dump: TIMEOUT, no dma data!\r\n");
    }
  }
#endif
}

void Audio_Task(void)
{
  /* ---- 1. 读走就绪标志并立即清零 ----
   * 必须原子完成：若中断在"读"和"清"两条指令之间置位，该标志会被清掉，
   * 整整半帧数据被丢弃，画面上表现为固定间隔（128 采样）的竖线。
   * 用短暂关中断保证读-清原子（I2S 中断最多被推迟几条指令）*/
  uint32_t primask = __get_PRIMASK();
  __disable_irq();
  uint8_t rdy = data_ready;
  data_ready = 0u;
  __set_PRIMASK(primask);

  if (rdy == 0u)
  {
    return;                            /* 无新数据，主循环继续空转 */
  }

  /* ---- 2. 逐半帧处理（HT 与 TC 可能同时就绪，最多两半）----
   * 时间预算：半传输每 16ms 一次，需在 16ms 内消费完；
   * 实测 Stat+Feed 共约 10us，余量极大 */
  if (rdy & DATA_READY_HALF)
  {
    Audio_Stat(i2s_buf, 512);          /* RMS / 峰值（调试验证采集）*/
    Audio_Feed(i2s_buf, 512);          /* 送入 FFT 帧累积 */
  }
  if (rdy & DATA_READY_FULL)
  {
    Audio_Stat(&i2s_buf[512], 512);
    Audio_Feed(&i2s_buf[512], 512);
  }

  /* ---- 3. 攒满一帧（1024 点 = 64ms 音频）才做 FFT 与检峰 ---- */
  if (fft_ready_flag)
  {
    fft_ready_flag = 0;
    Audio_Process();
  }
}

const float32_t *Audio_GetMag(void)
{
  return mag;
}

uint32_t Audio_GetMagBins(void)
{
  return FFT_SIZE / 2 + 1;
}

void Audio_ScopeSnapshot(int32_t *dst, uint32_t n)
{
  if (n > SCOPE_LEN)
  {
    n = SCOPE_LEN;
  }
  /* 从最旧的开始拷，保证 dst[0]..dst[n-1] 时间顺序连续 */
  uint32_t start = (scope_wr + SCOPE_LEN - n) % SCOPE_LEN;
  for (uint32_t i = 0; i < n; i++)
  {
    dst[i] = scope_buf[(start + i) % SCOPE_LEN];
  }
}

/* USER CODE END 0 */
