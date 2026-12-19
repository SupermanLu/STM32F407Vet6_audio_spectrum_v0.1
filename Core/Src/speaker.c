/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    speaker.c
  * @brief   跟音器：TIM4_CH1 (PB6) PWM 输出跟随检测到的音高
  *
  * TIM4 挂 APB1，定时器时钟 = 2 × PCLK1 = 2 × 42MHz = 84MHz
  * PWM 频率计算：f = 84MHz / ((PSC+1) × (ARR+1))
  *   对每个目标频率动态选 PSC 使 ARR ≤ 65535（TIM4 是 16 位）
  ******************************************************************************
  */
/* USER CODE END Header */

#include "speaker.h"
#include "audio.h"
#include "main.h"
#include <math.h>

/* USER CODE BEGIN 0 */

/* TIM4 定时器时钟 84MHz（APB1=42MHz，TIMCLK = 2×PCLK1） */
#define SPEAKER_TIM_CLK   84000000UL

static TIM_HandleTypeDef htim4;
static float    cur_freq = 0.0f;     /* 当前输出的频率，0=静音 */

/* ---------------------------------------------------------------------------
 * 配置 PB6 为 TIM4_CH1 复用推挽输出
 * ------------------------------------------------------------------------- */
static void Speaker_GpioInit(void)
{
  GPIO_InitTypeDef GPIO_InitStruct = {0};

  __HAL_RCC_GPIOB_CLK_ENABLE();
  __HAL_RCC_TIM4_CLK_ENABLE();

  GPIO_InitStruct.Pin       = GPIO_PIN_6;
  GPIO_InitStruct.Mode      = GPIO_MODE_AF_PP;
  GPIO_InitStruct.Pull      = GPIO_NOPULL;
  GPIO_InitStruct.Speed     = GPIO_SPEED_FREQ_HIGH;
  GPIO_InitStruct.Alternate = GPIO_AF2_TIM4;
  HAL_GPIO_Init(GPIOB, &GPIO_InitStruct);
}

/* ---------------------------------------------------------------------------
 * 初始化：TIM4 PWM 通道1，输出频率 0（静音）
 * ------------------------------------------------------------------------- */
void Speaker_Init(void)
{
  TIM_OC_InitTypeDef sConfigOC = {0};

  Speaker_GpioInit();

  htim4.Instance           = TIM4;
  htim4.Init.Prescaler     = 0;
  htim4.Init.CounterMode   = TIM_COUNTERMODE_UP;
  htim4.Init.Period        = 1000;     /* 先给个占位值，后面按频率动态设 */
  htim4.Init.ClockDivision = TIM_CLOCKDIVISION_DIV1;
  htim4.Init.AutoReloadPreload = TIM_AUTORELOAD_PRELOAD_ENABLE;
  if (HAL_TIM_PWM_Init(&htim4) != HAL_OK)
  {
    Error_Handler();
  }

  sConfigOC.OCMode     = TIM_OCMODE_PWM1;
  sConfigOC.Pulse      = 0;            /* CCR=0 -> 输出恒低 = 静音 */
  sConfigOC.OCPolarity = TIM_OCPOLARITY_HIGH;
  sConfigOC.OCFastMode = TIM_OCFAST_DISABLE;
  if (HAL_TIM_PWM_ConfigChannel(&htim4, &sConfigOC, TIM_CHANNEL_1) != HAL_OK)
  {
    Error_Handler();
  }

  HAL_TIM_PWM_Start(&htim4, TIM_CHANNEL_1);
  cur_freq = 0.0f;
}

/* ---------------------------------------------------------------------------
 * 设置输出频率（Hz）；hz <= 0 表示静音
 * ------------------------------------------------------------------------- */
void Speaker_SetFreq(float hz)
{
  if (hz <= 0.0f)
  {
    /* PWM1 模式 CCR=0 -> 恒低 -> 静音 */
    __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, 0);
    cur_freq = 0.0f;
    return;
  }

  /* 限幅到人耳/定时器可合理输出的范围 */
  if (hz < 40.0f)  hz = 40.0f;
  if (hz > 8000.0f) hz = 8000.0f;

  /* 动态分频：psc = floor(f_tim / (hz * 65536))，保证 ARR <= 65535 */
  uint32_t psc = (uint32_t)((float)SPEAKER_TIM_CLK / (hz * 65536.0f));
  if (psc > 65535u) psc = 65535u;

  uint32_t base = SPEAKER_TIM_CLK / (psc + 1u);        /* 分频后的计数频率 */
  uint32_t arr  = (uint32_t)((float)base / hz + 0.5f); /* 周期计数值 */
  if (arr < 2u) arr = 2u;
  if (arr > 65535u) arr = 65535u;
  uint32_t period = arr - 1u;                          /* ARR = 周期-1 */

  __HAL_TIM_SET_PRESCALER(&htim4, psc);
  __HAL_TIM_SET_AUTORELOAD(&htim4, period);
  __HAL_TIM_SET_COMPARE(&htim4, TIM_CHANNEL_1, (period + 1u) / 2u);  /* 50% 占空比 */

  cur_freq = hz;
}

/* ---------------------------------------------------------------------------
 * 主循环任务：跟随 audio_freq 更新 PWM（20ms 节流 + 稳定确认）
 * ------------------------------------------------------------------------- */
void Speaker_Task(void)
{
  static uint32_t last = 0;
  static float    cand = 0.0f;      /* 候选频率（稳定确认用）*/
  static uint8_t  stable_cnt = 0;   /* 连续确认次数 */
  static uint32_t tone_tick = 0;    /* 当前音开始时间（自激保护计时）*/
  static uint8_t  fb_hold = 0;      /* 1 = 自激保护等待中（等安静再放开）*/

#if !SPEAKER_ENABLE
  (void)last; (void)cand; (void)stable_cnt; (void)tone_tick; (void)fb_hold;
  return;
#else
  uint32_t now = HAL_GetTick();
  if ((uint32_t)(now - last) < (uint32_t)SPEAKER_TASK_MS)
  {
    return;
  }
  last = now;

#if (SPEAKER_MAX_MS > 0)
  /* ---- 自激保护 ----
   * 喇叭的声音会被麦克风收回去（声学正反馈）：检测到"有效音高"其实就是自己
   * 发的音，于是稳定确认永远通过 -> 一直响个不停（像蜂鸣器，咳嗽一声触发后
   * 停不下来）。解决办法：
   *   1) 同一个音连续播放超过 SPEAKER_MAX_MS 就强制静音；
   *   2) 静音后进入等待(fb_hold)，直到麦克风听到环境安静（电平低于门限-3dB）
   *      才重新允许触发——否则刚静音就会被自己残响再次触发，等于没停。 */
  if (fb_hold)
  {
    if (audio_level_db < (SPEAKER_MIN_DB - 3.0f))
    {
      fb_hold = 0;                  /* 环境安静了，放开 */
    }
    else
    {
      if (cur_freq > 0.0f)
      {
        Speaker_SetFreq(0.0f);
      }
      cand = 0.0f;
      stable_cnt = 0;
      return;
    }
  }
  if (cur_freq > 0.0f && (uint32_t)(now - tone_tick) > (uint32_t)SPEAKER_MAX_MS)
  {
    Speaker_SetFreq(0.0f);          /* 强制静音 */
    cand = 0.0f;
    stable_cnt = 0;
    fb_hold = 1;
    return;
  }
#endif

#if SPEAKER_ONLY_WHEN_VALID
  /* 电平太低 / 无有效音高 -> 静音。
   * 关键：audio_valid 的门限是 -60dBFS，底噪就在 -60~-66dB 附近会随机波动，
   * 所以喇叭必须用更高的门限（SPEAKER_MIN_DB），否则安静时会被底噪误检
   * 成随机音高，喇叭一直乱响 —— 这就是"很吵的噪音"的主要来源。 */
  if (!audio_valid || audio_level_db < SPEAKER_MIN_DB || audio_freq < 40.0f)
  {
    cand = 0.0f;
    stable_cnt = 0;
    if (cur_freq > 0.0f)
    {
      Speaker_SetFreq(0.0f);
    }
    return;
  }
#endif

  /* 音高稳定确认：同一频率（容差 = max(±6%, ±12Hz)）连续 SPEAKER_STABLE_N 次
   * 才真正输出。检测结果偶尔会跳一个八度/跳几百 Hz，不确认的话喇叭会跟着乱跳 */
  float f = audio_freq;
  float tol = cand * SPEAKER_TOL_PCT;
  if (tol < SPEAKER_TOL_MIN_HZ)
  {
    tol = SPEAKER_TOL_MIN_HZ;
  }
  if (cand > 0.0f && fabsf(f - cand) <= tol)
  {
    if (stable_cnt < SPEAKER_STABLE_N)
    {
      stable_cnt++;
    }
  }
  else
  {
    cand = f;
    stable_cnt = 1;
  }

  if (stable_cnt >= SPEAKER_STABLE_N && fabsf(cand - cur_freq) > 1.5f)
  {
    Speaker_SetFreq(cand);
    tone_tick = now;               /* 换音重新计自激保护时间 */
  }
#endif
}

/* USER CODE END 0 */
