/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    scope.c
  * @brief   LCD 实时波形显示（示波器风格，横屏 480x320）
  *
  * 数据流：
  *   Audio_Feed -> scope_buf[480] 环形缓冲（audio.c 维护，始终是最新 480 点）
  *        |
  *        v  [主循环 Scope_Task]
  *   帧开始：Audio_ScopeSnapshot() 抓 480 点快照 -> 算自动增益 -> 算 trace_y[480]
  *           + 重画电平条
  *   帧过程：每次调用推送 1 行（背景 + 中心虚线 + 波形折线），共 150 行
  *
  * 为什么逐行推送而不是整帧一次画完：
  *   整帧 150 行约 70~90ms，会远超音频半缓冲 16ms 的消费期限导致数据被覆盖；
  *   拆成每次 1 行（约 0.5ms）后，主循环每隔 0.5ms 就能回到 Audio_Task()
  *   消费 DMA 标志，音频通路永远优先。
  *
  * 绘制算法（无帧缓冲，逐行光栅化）：
  *   对屏幕第 row 行，遍历折线相邻两点 (i, y[i])-(i+1, y[i+1])，
  *   只要该线段跨过 row 行，就在第 i 列打点——即把折线"扫"出来。
  *   每行用 Lcd_WriteData_Batch 一次性批量推送 480 像素。
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "scope.h"
#include "audio.h"
#include "lcd.h"
#include "tim.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

/* USER CODE BEGIN 0 */

/* ---------------- 颜色（RGB565，见 lcd.h）---------------- */
#define SCOPE_BG      BLACK      /* 背景：示波器经典黑 */
#define SCOPE_FG      GREEN      /* 波形：示波器经典绿 */
#define SCOPE_GRID    GRAY       /* 中心虚线 / 边框 */
#define SCOPE_TITLE   DARKBLUE   /* 标题条 */
#define SCOPE_BARBG   BLACK      /* 电平条底 */
#define SCOPE_BARFG   GREEN      /* 电平条填充 */

/* ---------------- 静态缓冲（严禁局部大数组，栈只有 8KB）---------------- */
static u16     rowbuf[SCOPE_W];       /* 单行像素缓冲（RGB565 x 480）*/

/* ---------------- 状态 ---------------- */
static uint16_t  row_idx;          /* 本帧正在推送的行号（0~149）*/
static uint8_t   frame_active;     /* 1 = 一帧正在进行中 */
static uint32_t  frame_start;      /* 本帧起始时刻（HAL_GetTick）*/

#if (SCOPE_MODE == 0)
static int32_t snap[SCOPE_LEN];       /* 帧快照：本帧要显示的 480 个采样 */
static int16_t trace_y[SCOPE_LEN];    /* 采样 -> 波形区内的 y 坐标(0~149) */
static float   scope_gain;            /* 当前缩放系数（自动增益用）*/
#else
static u16 spec_h[SCOPE_SPEC_BARS];   /* 每根频谱柱高度（像素）*/
#endif

/* 24bit 满幅值 */
#define SCOPE_FULL_SCALE   8388608.0f

/* ---------------------------------------------------------------------------
 * 填充矩形（按行批量推送，Init 时画静态界面用）
 * ------------------------------------------------------------------------- */
static void Scope_FillRect(u16 x0, u16 y0, u16 x1, u16 y1, u16 color)
{
  if (x1 > SCOPE_W - 1) x1 = SCOPE_W - 1;
  if (y1 > SCOPE_H - 1) y1 = SCOPE_H - 1;

  for (u16 y = y0; y <= y1; y++)
  {
    for (u16 x = x0; x <= x1; x++)
    {
      rowbuf[x] = color;
    }
    LCD_SetWindows(x0, y, x1, y);
    Lcd_WriteData_Batch(&rowbuf[x0], (u32)(x1 - x0 + 1));
  }
}

/* ---------------------------------------------------------------------------
 * 静态界面：整屏黑底 + 标题条 + 波形窗口边框 + 电平条底板
 * ------------------------------------------------------------------------- */
static void Scope_DrawStatic(void)
{
  Scope_FillRect(0, 0, SCOPE_W - 1, SCOPE_H - 1, SCOPE_BG);   /* 整屏黑底（盖住启动白屏）*/

  Scope_FillRect(0, 0, SCOPE_W - 1, 23, SCOPE_TITLE);         /* 标题条 */
  Scope_FillRect(0, 24, SCOPE_W - 1, 26, SCOPE_GRID);         /* 标题条下分隔线 */

  Scope_FillRect(0, 28, SCOPE_W - 1, 29, SCOPE_GRID);         /* 波形区上边框（2px）*/
  Scope_FillRect(0, 180, SCOPE_W - 1, 181, SCOPE_GRID);       /* 波形区下边框（2px）*/

  /* 电平条底板（外框灰，内底黑，填充色每帧更新）*/
  Scope_FillRect(SCOPE_BAR_X0 - 2, SCOPE_BAR_Y0 - 2,
                 SCOPE_BAR_X0 + SCOPE_BAR_W + 1, SCOPE_BAR_Y0 + SCOPE_BAR_H + 1,
                 SCOPE_GRID);
  Scope_FillRect(SCOPE_BAR_X0, SCOPE_BAR_Y0,
                 SCOPE_BAR_X0 + SCOPE_BAR_W - 1, SCOPE_BAR_Y0 + SCOPE_BAR_H - 1,
                 SCOPE_BARBG);
}

/* ---------------------------------------------------------------------------
 * 电平条：按 RMS(dBFS) 映射，-60dBFS -> 0 格，0dBFS -> 满格
 * ------------------------------------------------------------------------- */
static void Scope_DrawLevelBar(void)
{
  int db10 = (int)(audio_level_db * 10.0f);           /* 0.1dB 分辨率 */
  int w = (db10 + 600) * SCOPE_BAR_W / 600;            /* -60.0dB -> 0, 0dB -> 满格 */
  if (w < 0)            w = 0;
  if (w > SCOPE_BAR_W)  w = SCOPE_BAR_W;

  for (u16 y = SCOPE_BAR_Y0; y < SCOPE_BAR_Y0 + SCOPE_BAR_H; y++)
  {
    for (u16 i = 0; i < SCOPE_BAR_W; i++)
    {
      rowbuf[SCOPE_BAR_X0 + i] = (i < (u16)w) ? SCOPE_BARFG : SCOPE_BARBG;
    }
    LCD_SetWindows(SCOPE_BAR_X0, y, SCOPE_BAR_X0 + SCOPE_BAR_W - 1, y);
    Lcd_WriteData_Batch(&rowbuf[SCOPE_BAR_X0], SCOPE_BAR_W);
  }
}

/* ===========================================================================
 * LCD 文字显示
 *   5x7 点阵字库（ASCII 0x20~0x5A：空格、常用符号、0-9、大写字母）
 *   每字符 5 列 x 7 行；每列 1 字节，bit0 = 顶行
 *   支持整数倍放大（scale=1 即 6x7 像素）
 * ========================================================================= */
static const u8 font5x7[59][5] = {
  {0x00,0x00,0x00,0x00,0x00}, /* ' ' */
  {0x00,0x00,0x5F,0x00,0x00}, /* '!' */
  {0x00,0x07,0x00,0x07,0x00}, /* '"' */
  {0x14,0x7F,0x14,0x7F,0x14}, /* '#' */
  {0x24,0x2A,0x7F,0x2A,0x12}, /* '$' */
  {0x23,0x13,0x08,0x64,0x62}, /* '%' */
  {0x36,0x49,0x55,0x22,0x50}, /* '&' */
  {0x00,0x05,0x03,0x00,0x00}, /* ''' */
  {0x00,0x1C,0x22,0x41,0x00}, /* '(' */
  {0x00,0x41,0x22,0x1C,0x00}, /* ')' */
  {0x14,0x08,0x3E,0x08,0x14}, /* '*' */
  {0x08,0x08,0x3E,0x08,0x08}, /* '+' */
  {0x00,0x50,0x30,0x00,0x00}, /* ',' */
  {0x08,0x08,0x08,0x08,0x08}, /* '-' */
  {0x00,0x60,0x60,0x00,0x00}, /* '.' */
  {0x20,0x10,0x08,0x04,0x02}, /* '/' */
  {0x3E,0x51,0x49,0x45,0x3E}, /* '0' */
  {0x00,0x42,0x7F,0x40,0x00}, /* '1' */
  {0x42,0x61,0x51,0x49,0x46}, /* '2' */
  {0x21,0x41,0x45,0x4B,0x31}, /* '3' */
  {0x18,0x14,0x12,0x7F,0x10}, /* '4' */
  {0x27,0x45,0x45,0x45,0x39}, /* '5' */
  {0x3C,0x4A,0x49,0x49,0x30}, /* '6' */
  {0x01,0x71,0x09,0x05,0x03}, /* '7' */
  {0x36,0x49,0x49,0x49,0x36}, /* '8' */
  {0x06,0x49,0x49,0x29,0x1E}, /* '9' */
  {0x00,0x36,0x36,0x00,0x00}, /* ':' */
  {0x00,0x56,0x36,0x00,0x00}, /* ';' */
  {0x00,0x08,0x14,0x22,0x41}, /* '<' */
  {0x14,0x14,0x14,0x14,0x14}, /* '=' */
  {0x41,0x22,0x14,0x08,0x00}, /* '>' */
  {0x02,0x01,0x51,0x09,0x06}, /* '?' */
  {0x32,0x49,0x79,0x41,0x3E}, /* '@' */
  {0x7E,0x11,0x11,0x11,0x7E}, /* 'A' */
  {0x7F,0x49,0x49,0x49,0x36}, /* 'B' */
  {0x3E,0x41,0x41,0x41,0x22}, /* 'C' */
  {0x7F,0x41,0x41,0x22,0x1C}, /* 'D' */
  {0x7F,0x49,0x49,0x49,0x41}, /* 'E' */
  {0x7F,0x09,0x09,0x09,0x01}, /* 'F' */
  {0x3E,0x41,0x49,0x49,0x7A}, /* 'G' */
  {0x7F,0x08,0x08,0x08,0x7F}, /* 'H' */
  {0x00,0x41,0x7F,0x41,0x00}, /* 'I' */
  {0x20,0x40,0x41,0x3F,0x01}, /* 'J' */
  {0x7F,0x08,0x14,0x22,0x41}, /* 'K' */
  {0x7F,0x40,0x40,0x40,0x40}, /* 'L' */
  {0x7F,0x02,0x0C,0x02,0x7F}, /* 'M' */
  {0x7F,0x04,0x08,0x10,0x7F}, /* 'N' */
  {0x3E,0x41,0x41,0x41,0x3E}, /* 'O' */
  {0x7F,0x09,0x09,0x09,0x06}, /* 'P' */
  {0x3E,0x41,0x51,0x21,0x5E}, /* 'Q' */
  {0x7F,0x09,0x19,0x29,0x46}, /* 'R' */
  {0x46,0x49,0x49,0x49,0x31}, /* 'S' */
  {0x01,0x01,0x7F,0x01,0x01}, /* 'T' */
  {0x3F,0x40,0x40,0x40,0x3F}, /* 'U' */
  {0x1F,0x20,0x40,0x20,0x1F}, /* 'V' */
  {0x3F,0x40,0x38,0x40,0x3F}, /* 'W' */
  {0x63,0x14,0x08,0x14,0x63}, /* 'X' */
  {0x07,0x08,0x70,0x08,0x07}, /* 'Y' */
  {0x61,0x51,0x49,0x45,0x43}  /* 'Z' */
};

/* 画一个字符（scale 倍放大），背景色一并填充，所以不需要先清屏 */
static void Scope_DrawChar(u16 x, u16 y, char ch, u8 scale, u16 color, u16 bg)
{
  if (ch < 0x20 || ch > 0x5A) ch = ' ';
  const u8 *g = font5x7[ch - 0x20];
  u16 w = 6 * scale;              /* 5 列 + 1 列间隙 */
  u16 h = 7 * scale;

  for (u16 ry = 0; ry < h; ry++)
  {
    u8 r = (u8)(ry / scale);
    for (u16 rx = 0; rx < w; rx++)
    {
      u16 cx = (u16)(rx / scale);
      u16 col = bg;
      if (cx < 5 && ((g[cx] >> r) & 1u))
      {
        col = color;
      }
      rowbuf[rx] = col;
    }
    LCD_SetWindows(x, (u16)(y + ry), (u16)(x + w - 1), (u16)(y + ry));
    Lcd_WriteData_Batch(rowbuf, w);
  }
}

/* 画一行文字（从左到右）*/
static void Scope_DrawText(u16 x, u16 y, const char *s, u8 scale, u16 color, u16 bg)
{
  while (*s)
  {
    Scope_DrawChar(x, y, *s++, scale, color, bg);
    x = (u16)(x + 6 * scale);
  }
}

/* 数字文本刷新状态机：每帧只画一个字段（单次约 2~3ms，不拖累音频）*/
static void Scope_UpdateText(void)
{
  static u8 slot = 0;
  char tmp[16];
  char buf[16];

  switch (slot)
  {
    case 0:   /* 大号音名：如 "A4" / "C#5" / "--" */
      snprintf(buf, sizeof buf, "%-3s", audio_note);
      Scope_DrawText(16, 226, buf, 4, GREEN, SCOPE_BG);
      break;

    case 1:   /* 频率：如 "F=440HZ" */
    {
      int f = audio_valid ? (int)(audio_freq + 0.5f) : 0;
      snprintf(tmp, sizeof tmp, "F=%dHZ", f);
      snprintf(buf, sizeof buf, "%-8s", tmp);
      Scope_DrawText(150, 226, buf, 3, GREEN, SCOPE_BG);
      break;
    }

    case 2:   /* 音分偏差：如 "C=+5" / "C=-12" */
    {
      int c = (int)(audio_cents >= 0.0f ? audio_cents + 0.5f : audio_cents - 0.5f);
      if (c >= 0) snprintf(tmp, sizeof tmp, "C=+%d", c);
      else        snprintf(tmp, sizeof tmp, "C=%d", c);
      snprintf(buf, sizeof buf, "%-8s", tmp);
      Scope_DrawText(150, 254, buf, 2, WHITE, SCOPE_BG);
      break;
    }

    default:
      break;
  }

  slot++;
  if (slot >= 3) slot = 0;
}

/* ---------------------------------------------------------------------------
 * 推送波形区的某一行（row: 0~149，窗口内坐标）
 * 本函数约 0.5ms，是 Scope_Task 单次工作的全部内容
 * ------------------------------------------------------------------------- */
#if (SCOPE_MODE == 0)
static void Scope_RenderRow(u16 row)
{
  u16 y = (u16)(SCOPE_WIN_Y0 + row);   /* 换算到屏幕坐标 */

  /* 1. 整行铺背景 */
  for (u16 x = 0; x < SCOPE_W; x++)
  {
    rowbuf[x] = SCOPE_BG;
  }

  /* 2. 中心虚线（只在窗口中间那一行画，6px 周期、3px 实线）*/
  if (row == SCOPE_WAVE_H / 2)
  {
    for (u16 x = 0; x < SCOPE_W; x++)
    {
      if ((x % 6) < 3)
      {
        rowbuf[x] = SCOPE_GRID;
      }
    }
  }

  /* 3. 波形折线光栅化：相邻两点线段若跨过本行，就在起点列打点。
   *    陡峭段会自然形成竖线，平缓段形成阶梯——即标准折线效果 */
  for (u16 i = 0; i < SCOPE_LEN; i++)
  {
    int16_t ya = trace_y[i];
    int16_t yb = (i + 1 < SCOPE_LEN) ? trace_y[i + 1] : ya;
    int16_t lo = (ya < yb) ? ya : yb;
    int16_t hi = (ya < yb) ? yb : ya;
    if (row >= lo && row <= hi)
    {
      rowbuf[i] = SCOPE_FG;
    }
  }

  /* 4. 批量推送这一行（480 像素，一次 SPI 发送）*/
  LCD_SetWindows(0, y, SCOPE_W - 1, y);
  Lcd_WriteData_Batch(rowbuf, SCOPE_W);
}
#else
/* ---------------------------------------------------------------------------
 * 频谱模式（SCOPE_MODE=1）：用 audio.c 的 FFT 幅度谱 mag[] 画柱状图
 *   - 横轴：0 ~ SCOPE_SPEC_FMAX(4kHz)，80 根柱，每根 6px
 *   - 纵轴：dBFS，满幅正弦=0dB，映射到 [-85dB, -10dB] → [0, 150px]
 *   - 每根柱取该频段内最大 bin（不会漏掉窄峰）
 *   - 快升慢降的峰值保持，画面更稳
 * ------------------------------------------------------------------------- */

/* 从 mag[] 更新每根柱的高度 */
static void Scope_UpdateSpectrum(void)
{
  const float32_t *m = Audio_GetMag();
  uint32_t nbins = Audio_GetMagBins();                 /* FFT_SIZE/2+1 = 513 */
  const float bin_hz = AUDIO_FS / (float)FFT_SIZE;     /* 15.625Hz/bin */
  uint32_t max_bin = (uint32_t)(SCOPE_SPEC_FMAX / bin_hz);   /* 256 (4kHz) */
  if (max_bin >= nbins)             max_bin = nbins - 1;
  if (max_bin <= SCOPE_SPEC_BARS)   max_bin = SCOPE_SPEC_BARS + 1;

  /* 满幅正弦经 Hann 窗后 rfft 峰值约 N/4，用它当 0dB 参考 */
  const float ref_db = 20.0f * log10f((float)FFT_SIZE / 4.0f);

  for (u16 b = 0; b < SCOPE_SPEC_BARS; b++)
  {
    uint32_t k0 = 1 + (uint32_t)b * (max_bin - 1) / SCOPE_SPEC_BARS;
    uint32_t k1 = 1 + (uint32_t)(b + 1) * (max_bin - 1) / SCOPE_SPEC_BARS;
    if (k1 <= k0) k1 = k0 + 1;

    float mx = 0.0f;
    for (uint32_t k = k0; k < k1 && k <= max_bin; k++)
    {
      if (m[k] > mx) mx = m[k];
    }

    float db = 20.0f * log10f(mx + 1e-9f) - ref_db;
    float h = (db - SCOPE_SPEC_DB_MIN) * (float)SCOPE_WAVE_H
            / (SCOPE_SPEC_DB_MAX - SCOPE_SPEC_DB_MIN);
    if (h < 0.0f) h = 0.0f;
    if (h > (float)SCOPE_WAVE_H) h = (float)SCOPE_WAVE_H;

    if ((u16)h >= spec_h[b])
    {
      spec_h[b] = (u16)h;                        /* 快升 */
    }
    else
    {
      spec_h[b] = (u16)((float)spec_h[b] * 0.80f); /* 慢降 */
    }
  }
}

/* 推送波形区的某一行（频谱柱状图）*/
static void Scope_RenderRowSpec(u16 row)
{
  u16 y = (u16)(SCOPE_WIN_Y0 + row);
  for (u16 x = 0; x < SCOPE_W; x++)
  {
    rowbuf[x] = SCOPE_BG;
  }

  const u16 bar_w = SCOPE_W / SCOPE_SPEC_BARS;   /* 6px，画 5px 留 1px 缝隙 */
  for (u16 b = 0; b < SCOPE_SPEC_BARS; b++)
  {
    if (spec_h[b] == 0) continue;
    if (row < (u16)(SCOPE_WAVE_H - spec_h[b])) continue;  /* 柱顶以上不画 */

    /* 颜色随柱高变化：底部绿、中部黄、顶部红（像音量表）*/
    u16 lvl = (u16)(SCOPE_WAVE_H - row);
    u16 col;
    if ((u32)lvl * 100 >= (u32)SCOPE_WAVE_H * 85)      col = RED;
    else if ((u32)lvl * 100 >= (u32)SCOPE_WAVE_H * 60) col = YELLOW;
    else                                               col = GREEN;

    u16 x0 = (u16)(b * bar_w);
    for (u16 x = x0; x < (u16)(x0 + bar_w - 1); x++)
    {
      rowbuf[x] = col;
    }
  }

  LCD_SetWindows(0, y, SCOPE_W - 1, y);
  Lcd_WriteData_Batch(rowbuf, SCOPE_W);
}
#endif

/* ---------------------------------------------------------------------------
 * 对外接口
 * ------------------------------------------------------------------------- */
void Scope_Init(void)
{
  /* 背光 PWM：TIM2_CH2（PA1）。TIM2 周期 ARR=99（20kHz），给 80% 亮度 */
  HAL_TIM_PWM_Start(&htim2, TIM_CHANNEL_2);
  __HAL_TIM_SET_COMPARE(&htim2, TIM_CHANNEL_2, 80);

  LCD_Init();               /* ILI9488 初始化 + 快速清屏（约 0.2s）*/
  Scope_DrawStatic();       /* 画静态界面 */
  Scope_DrawText(156, 5, "AUDIO SPECTRUM", 2, WHITE, SCOPE_TITLE);  /* 标题 */

  frame_active = 0;
  row_idx      = 0;
  frame_start  = 0;
#if (SCOPE_MODE == 0)
  scope_gain   = 0.0f;      /* 0 = 还没初始化，首帧直接跳到目标增益 */
#endif
}

void Scope_Task(void)
{
  uint32_t now = HAL_GetTick();

  /* ============ 帧起始：抓快照、算增益和坐标、画电平条 ============ */
  if (!frame_active)
  {
    if ((uint32_t)(now - frame_start) < (uint32_t)SCOPE_FRAME_MS)
    {
      return;                       /* 还没到下一帧时间，让出主循环 */
    }
    frame_start = now;

#if (SCOPE_MODE == 0)
    /* 1. 抓 480 点快照。
     *    必须快照：逐行推送要 70~90ms，期间环形缓冲会被新数据覆盖，
     *    不抓快照会导致波形上半帧和下半帧来自不同时刻（撕裂）*/
    Audio_ScopeSnapshot(snap, SCOPE_LEN);

    /* 1.5 示波器 AC 耦合：去掉本帧采样的直流均值 */
    int64_t dc_sum = 0;
    for (u16 i = 0; i < SCOPE_LEN; i++)
    {
      dc_sum += (int64_t)snap[i];
    }
    int32_t dc = (int32_t)(dc_sum / SCOPE_LEN);
    for (u16 i = 0; i < SCOPE_LEN; i++)
    {
      snap[i] -= dc;
    }

    /* 2. 增益：固定满幅，或按本帧峰值自动缩放（带平滑，避免画面"呼吸"）*/
#if SCOPE_AUTO_GAIN
    int32_t pk = 0;
    for (u16 i = 0; i < SCOPE_LEN; i++)
    {
      int32_t a = (snap[i] < 0) ? -snap[i] : snap[i];
      if (a > pk) pk = a;
    }
    if (pk < SCOPE_NOISE_GATE)
    {
      /* 静音：用极小固定增益，波形保持贴中心的平直线，不放大底噪 */
      scope_gain = (float)(SCOPE_WAVE_H / 2 - 3) / SCOPE_FULL_SCALE;
    }
    else
    {
      float target = (float)(SCOPE_WAVE_H / 2 - 3) / (float)pk;
      if (scope_gain <= 0.0f)
      {
        scope_gain = target;               /* 首帧直接到位 */
      }
      else
      {
        scope_gain += (target - scope_gain) * 0.15f;
      }
    }
#else
    scope_gain = (float)(SCOPE_WAVE_H / 2 - 3) / SCOPE_FULL_SCALE;
#endif

    /* 3. 采样 -> 波形坐标（窗口内，y 向下为正；留 1px 边距不压边框）*/
    int16_t cy = SCOPE_WAVE_H / 2;
    for (u16 i = 0; i < SCOPE_LEN; i++)
    {
      int16_t yv = cy - (int16_t)((float)snap[i] * scope_gain);
      if (yv < 1)                yv = 1;
      if (yv > SCOPE_WAVE_H - 2) yv = SCOPE_WAVE_H - 2;
      trace_y[i] = yv;
    }
#else
    /* 频谱模式：直接从 FFT 幅度谱更新柱高 */
    Scope_UpdateSpectrum();
#endif

    /* 4. 电平条 + 文字（每帧只刷新一个字段，轮流刷新音名/频率/音分）*/
    Scope_DrawLevelBar();
    Scope_UpdateText();

    row_idx      = 0;
    frame_active = 1;
  }

  /* ============ 帧过程：每次只推送一行 ============ */
#if (SCOPE_MODE == 0)
  Scope_RenderRow(row_idx);
#else
  Scope_RenderRowSpec(row_idx);
#endif
  row_idx++;
  if (row_idx >= SCOPE_WAVE_H)
  {
    frame_active = 0;      /* 一帧画完，等下一个节流 */
  }
}

/* USER CODE END 0 */
