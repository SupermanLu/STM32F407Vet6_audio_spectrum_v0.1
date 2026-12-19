/**
  * @file    xpt2046.c
  * @brief   XPT2046 触摸屏软件 SPI 驱动实现
  *
  *  - XPT2046 使用 SPI 兼容协议，片选低有效，命令/数据 8bit 写入，
  *    ADC 结果 12bit 读出，需在命令后补一个 dummy bit。
  *  - 本驱动用 GPIO 模拟 SPI（软件时序），不占用硬件 SPI 外设。
  *  - 提供 DWT 微秒延时替代官方 delay_us，不占用 SysTick、不影响 HAL 时基。
  */
#include "xpt2046.h"

/* ---------------------------------------------------------------------------
 * DWT 微秒延时（替代 delay_us）
 * 依赖：系统时钟已在 main 中经 SystemClock_Config 初始化，
 *      需在 TP_Init() 中开启 DWT 计数（CoreDebug->DEMCR 使能）。
 * -------------------------------------------------------------------------*/
static uint32_t g_us_per_tick = 0;   /* 每次时钟跳变对应的纳秒数（近似） */

static void DWT_DelayInit(void)
{
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;          /* 使能 DWT 追踪 */
    DWT->CYCCNT = 0;                                        /* 清零计数 */
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;                    /* 使能 CPU 周期计数器 */
}

static void DWT_DelayUs(uint32_t us)
{
    /* 以 168MHz 为例，1us ≈ 168 个周期，先动态测量近似值 */
    if (g_us_per_tick == 0) {
        g_us_per_tick = (SystemCoreClock / 1000000U) * 1;   /* 微秒对应的周期数 */
    }
    uint32_t start = DWT->CYCCNT;
    uint32_t ticks = g_us_per_tick * us;
    while ((DWT->CYCCNT - start) < ticks) { }               /* 循环等待 */
}

/* ---------------------------------------------------------------------------
 * 底层软件 SPI 字节收发
 * -------------------------------------------------------------------------*/
/* 写一个字节（命令/数据），主机模式，最高字节在前 */
static void TP_Write_Byte(uint8_t data)
{
    uint8_t i;
    for (i = 0; i < 8; i++) {
        if (data & 0x80) TP_DIN_H();
        else             TP_DIN_L();
        TP_CLK_H();
        DWT_DelayUs(1);
        TP_CLK_L();
        data <<= 1;
    }
}

/* 高位在前连续读 n 个 bit，返回读到的值 */
static uint16_t TP_ReadBits(uint8_t n)
{
    uint16_t value = 0;
    uint8_t i;
    for (i = 0; i < n; i++) {
        value <<= 1;
        if (TP_DO_READ() != GPIO_PIN_RESET) value |= 0x01;
        TP_CLK_H();
        DWT_DelayUs(1);
        TP_CLK_L();
    }
    return value;
}

/* ---------------------------------------------------------------------------
 * 公共 API
 * -------------------------------------------------------------------------*/

void TP_Init(void)
{
    /* GPIO 引脚已由 CubeMX 通过 MX_GPIO_Init() 初始化（main 中已调用），
       此处只需初始化 DWT 延时，并让 CS 片选默认拉高。 */
    DWT_DelayInit();
    TP_CS_H();
}

/* 从 XPT2046 读一次 X/Y 原始 12bit 坐标（带 2 次采样平均过滤抖） */
void TP_Read_XY(uint16_t *raw_x, uint16_t *raw_y)
{
    uint32_t x_sum = 0, y_sum = 0;
    uint8_t i;

    for (i = 0; i < 2; i++) {           /* 两次采样取平均，减少抖动 */
        TP_CS_L();

        /* 读 X：命令 0xD0 = 1101 0000，PEN&CH=1，SER=1，PD=00（省电，必回） */
        TP_Write_Byte(0xD0);
        /* 12bit 数据前补 1 个 dummy bit：共读 13 bit，取后 12 有效 */
        uint16_t x = TP_ReadBits(13) >> 1;
        x_sum += x;

        TP_Write_Byte(0x90);            /* 读 Y：命令 0x90 = 1001 0000 */
        uint16_t y = TP_ReadBits(13) >> 1;
        y_sum += y;

        TP_CS_H();
        DWT_DelayUs(2);
    }

    /* 平均，并限制在 12bit 内 */
    *raw_x = (uint16_t)(x_sum / 2);
    *raw_y = (uint16_t)(y_sum / 2);
}

/* 阻塞等待触摸按下，超时返回 1，按下返回 0 */
uint8_t TP_Wait_Until_Pressed(void)
{
    uint32_t timeout = 0xFFFFF;         /* 简单超时保护，避免死等 */
    while (TP_PRESSED() == 0) {
        if (--timeout == 0) return 1;   /* 超时未按下 */
    }
    return 0;                            /* 已按下 */
}