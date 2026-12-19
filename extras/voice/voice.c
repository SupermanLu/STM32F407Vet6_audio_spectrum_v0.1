/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    voice.c
  * @brief   语音录放（PWM 音频 DAC）：TIM4_CH1(PB6) + DMA1_Stream6(TIM4_UP)
  *
  * 播放原理：
  *   TIM4 以 84MHz/(ARR+1=656) ≈ 128kHz 产生 PWM 载波；
  *   DMA 循环从 ping-pong 缓冲(pwm_buf) 向 TIM4->CCR1 写占空比，
  *   DMA 请求源 = TIM4_UP（每个 PWM 周期触发一次，见 RM0090 DMA1 映射
  *   Stream6 Channel2 = TIM4_UP），所以 CCR1 的预装载在每个周期生效。
  *   每个 8kHz 采样重复占 16 个 PWM 周期(128kHz/16=8kHz)，
  *   外部 RC 低通把 128kHz 载波滤掉后得到模拟语音。
  *
  *   缓冲用 ping-pong：DMA 半传输(HT)/全传输(TC) 中断里各补一半，
  *   补的过程就是把下 32 个 PCM 采样展开成 512 个 CCR 值（ISR 250 次/秒）。
  *
  * 录音原理：
  *   audio.c 的 Audio_Feed 每采到一个 16kHz 左声道采样就调一次
  *   Voice_InputSample()；录音时两个相邻采样求平均 → 8kHz，存 int16 PCM。
  *   录满 3 秒后：去直流 → 峰值归一化 → 自动回放 3 秒 → 空闲。
  ******************************************************************************
  */
/* USER CODE END Header */

#include "voice.h"
#include "tim.h"
#include "main.h"
#include <string.h>

/* USER CODE BEGIN 0 */

/* ---------- PWM 音频硬件参数 ---------- */
#define VOICE_ARR        655u                     /* 载波 84MHz/656 ≈ 128kHz */
#define VOICE_CCR_MID    ((VOICE_ARR + 1u) / 2u)  /* 50% 占空比 = 静音中位 328 */
#define VOICE_CCR_AMP    25u                      /* 满幅采样对应的 CCR 摆幅（音量）*/

#define VOICE_EXP        16u                      /* 每个采样占 16 个 PWM 周期 */
#define VOICE_HALF       512u                     /* ping-pong 半区长度（元素）*/
#define VOICE_PWM_LEN    (VOICE_HALF * 2u)        /* 1024 个 CCR 值 */

/* ---------- 静态缓冲（48KB，不能放 CCMRAM：DMA 访问不到 CCMRAM）---------- */
static int16_t voice_pcm[VOICE_SAMPLES];
static uint16_t pwm_buf[VOICE_PWM_LEN];

/* ---------- 状态 ---------- */
static volatile uint8_t  vstate = VOICE_STATE_IDLE;
static volatile uint32_t rec_cnt = 0;         /* 已录采样数 */
static int32_t           rec_acc = 0;         /* 下采样累加（暂存上个采样）*/
static uint8_t           rec_phase = 0;
static volatile uint32_t voice_len = 0;       /* 可播放长度 */
static volatile uint32_t play_pos = 0;        /* 下一个要展开的采样下标 */
static volatile uint8_t  play_done = 0;       /* 展开到结尾了 */
static uint32_t          play_done_tick = 0;
static uint32_t          boot_tick = 0;
static uint8_t           boot_done = 0;

static DMA_HandleTypeDef hdma_tim4;

/* ---------- DMA 回调：展开下一半 CCR 数据 ---------- */
static void Voice_FillHalf(uint16_t *dst, uint32_t nsmp)
{
  for (uint32_t i = 0; i < nsmp; i++)
  {
    int16_t s = 0;
    if (play_pos < voice_len)
    {
      s = voice_pcm[play_pos++];
    }
    else
    {
      play_done = 1u;                  /* 播完了，后面补 0（静音）*/
    }

    /* 采样 -> CCR：中位 + s*摆幅/32768 */
    int32_t c = (int32_t)VOICE_CCR_MID
              + (((int32_t)s * (int32_t)VOICE_CCR_AMP) >> 15);
    if (c < 1)                        c = 1;
    if (c > (int32_t)VOICE_ARR)       c = (int32_t)VOICE_ARR;

    uint32_t base = i * VOICE_EXP;
    for (uint32_t k = 0; k < VOICE_EXP; k++)
    {
      dst[base + k] = (uint16_t)c;
    }
  }
}

static void Voice_DmaHalf(DMA_HandleTypeDef *hdma)
{
  (void)hdma;
  Voice_FillHalf(&pwm_buf[0], VOICE_HALF / VOICE_EXP);        /* 补前半区 */
}

static void Voice_DmaCplt(DMA_HandleTypeDef *hdma)
{
  (void)hdma;
  Voice_FillHalf(&pwm_buf[VOICE_HALF], VOICE_HALF / VOICE_EXP); /* 补后半区 */
}

/* DMA1_Stream6 中断入口（stm32f4xx_it.c 没生成它，定义在这里）*/
void DMA1_Stream6_IRQHandler(void)
{
  HAL_DMA_IRQHandler(&hdma_tim4);
}

/* ---------- 录音：由 audio.c 的 Audio_Feed 按 16kHz 调用 ---------- */
void Voice_InputSample(int32_t v24)
{
  if (vstate != VOICE_STATE_REC)
  {
    return;
  }

  /* 16k -> 8k：相邻两个采样求平均（简单抗混叠）*/
  if (rec_phase == 0u)
  {
    rec_acc = v24;
    rec_phase = 1u;
    return;
  }
  rec_phase = 0u;

  int32_t avg = (rec_acc + v24) >> 1;
  if (rec_cnt < VOICE_SAMPLES)
  {
    voice_pcm[rec_cnt++] = (int16_t)(avg >> 8);   /* 24bit -> 16bit */
  }
}

/* ---------- 录满后处理：去直流 + 峰值归一化 ---------- */
static void Voice_FinishRecord(void)
{
  uint32_t n = rec_cnt;
  if (n == 0u)
  {
    vstate = VOICE_STATE_IDLE;
    return;
  }

  /* 1. 去直流（INMP441 有固定直流偏置）*/
  int64_t sum = 0;
  for (uint32_t i = 0; i < n; i++)
  {
    sum += (int64_t)voice_pcm[i];
  }
  int32_t mean = (int32_t)(sum / (int64_t)n);

  /* 2. 求去直流后的峰值 */
  int32_t peak = 0;
  for (uint32_t i = 0; i < n; i++)
  {
    int32_t s = (int32_t)voice_pcm[i] - mean;
    if (s < 0) s = -s;
    if (s > peak) peak = s;
  }

  if (peak < 200)
  {
    /* 基本是静音，不播了 */
    voice_len = 0u;
    vstate = VOICE_STATE_IDLE;
    return;
  }

  /* 3. 归一化到满幅的 ~85%，放出来大小稳定；放大倍数封顶 60 免得吹底噪 */
  float scale = 28000.0f / (float)peak;
  if (scale > 60.0f) scale = 60.0f;

  for (uint32_t i = 0; i < n; i++)
  {
    int32_t s = (int32_t)((float)((int32_t)voice_pcm[i] - mean) * scale);
    if (s >  32767) s =  32767;
    if (s < -32768) s = -32768;
    voice_pcm[i] = (int16_t)s;
  }

  voice_len = n;
  vstate = VOICE_STATE_IDLE;
}

/* ---------- 开始播放 ---------- */
void Voice_StartPlay(void)
{
  if (voice_len == 0u)
  {
    return;
  }

  play_pos = 0u;
  play_done = 0u;
  play_done_tick = 0u;

  /* 1. TIM4 切到 128kHz 载波 PWM 模式 */
  TIM4->CR1 &= ~TIM_CR1_CEN;
  TIM4->PSC = 0u;
  TIM4->ARR = VOICE_ARR;
  TIM4->CCMR1 |= TIM_CCMR1_OC1PE;      /* CCR1 预装载，DMA 写入后在周期边界生效 */
  TIM4->CR1   |= TIM_CR1_ARPE;
  TIM4->CCR1  = VOICE_CCR_MID;
  TIM4->EGR   = TIM_EGR_UG;            /* 立即装载影子寄存器 */
  TIM4->SR    = 0u;

  /* 2. 先把两半缓冲填满 */
  Voice_FillHalf(&pwm_buf[0], VOICE_HALF / VOICE_EXP);
  Voice_FillHalf(&pwm_buf[VOICE_HALF], VOICE_HALF / VOICE_EXP);

  /* 3. DMA 循环：pwm_buf -> TIM4->CCR1，每个 update 事件搬一个 halfword */
  if (HAL_DMA_Start_IT(&hdma_tim4, (uint32_t)pwm_buf,
                       (uint32_t)&TIM4->CCR1, VOICE_PWM_LEN) != HAL_OK)
  {
    vstate = VOICE_STATE_IDLE;
    return;
  }
  TIM4->DIER |= TIM_DIER_UDE;          /* 使能 TIM4 update DMA 请求 */
  TIM4->CR1  |= TIM_CR1_CEN;

  vstate = VOICE_STATE_PLAY;
}

/* ---------- 停止播放 ---------- */
static void Voice_StopPlay(void)
{
  TIM4->DIER &= ~TIM_DIER_UDE;
  HAL_DMA_Abort(&hdma_tim4);
  TIM4->CCR1 = 0u;                     /* 输出恒低 -> 静音 */
  vstate = VOICE_STATE_IDLE;
}

/* ---------- 初始化 ---------- */
void Voice_Init(void)
{
  /* DMA1 Stream6 Channel2 = TIM4_UP（RM0090 Table 42）*/
  hdma_tim4.Instance = DMA1_Stream6;
  hdma_tim4.Init.Channel              = DMA_CHANNEL_2;
  hdma_tim4.Init.Direction            = DMA_MEMORY_TO_PERIPH;
  hdma_tim4.Init.PeriphInc            = DMA_PINC_DISABLE;
  hdma_tim4.Init.MemInc               = DMA_MINC_ENABLE;
  hdma_tim4.Init.PeriphDataAlignment  = DMA_PDATAALIGN_HALFWORD;
  hdma_tim4.Init.MemDataAlignment     = DMA_MDATAALIGN_HALFWORD;
  hdma_tim4.Init.Mode                 = DMA_CIRCULAR;
  hdma_tim4.Init.Priority             = DMA_PRIORITY_HIGH;
  hdma_tim4.Init.FIFOMode             = DMA_FIFOMODE_DISABLE;
  if (HAL_DMA_Init(&hdma_tim4) != HAL_OK)
  {
    Error_Handler();
  }
  hdma_tim4.XferHalfCpltCallback = Voice_DmaHalf;
  hdma_tim4.XferCpltCallback     = Voice_DmaCplt;

  HAL_NVIC_SetPriority(DMA1_Stream6_IRQn, 1, 0);   /* 比音频接收(0)低一级 */
  HAL_NVIC_EnableIRQ(DMA1_Stream6_IRQn);

  boot_tick = HAL_GetTick();
  boot_done = 0u;
  vstate = VOICE_STATE_IDLE;
  rec_cnt = 0u;
}

/* ---------- 开始录音 ---------- */
void Voice_StartRecord(void)
{
  rec_cnt   = 0u;
  rec_phase = 0u;
  voice_len = 0u;
  vstate    = VOICE_STATE_REC;
}

/* ---------- 主循环状态机 ---------- */
void Voice_Task(void)
{
  /* 上电延迟一下再开始录音，让 LCD 先显示出 REC */
  if (!boot_done)
  {
    if ((uint32_t)(HAL_GetTick() - boot_tick) >= (uint32_t)VOICE_START_DELAY_MS)
    {
      boot_done = 1u;
      Voice_StartRecord();
    }
    return;
  }

  if (vstate == VOICE_STATE_REC)
  {
    if (rec_cnt >= VOICE_SAMPLES)
    {
      Voice_FinishRecord();
      if (voice_len > 0u)
      {
        Voice_StartPlay();
      }
    }
  }
  else if (vstate == VOICE_STATE_PLAY)
  {
    if (play_done)
    {
      /* 最后补的静音让 DMA 跑一小段再停，避免咔哒声 */
      if (play_done_tick == 0u)
      {
        play_done_tick = HAL_GetTick();
      }
      else if ((uint32_t)(HAL_GetTick() - play_done_tick) >= 40u)
      {
        Voice_StopPlay();
      }
    }
  }
}

uint8_t Voice_GetState(void)
{
  return vstate;
}

/* USER CODE END 0 */
