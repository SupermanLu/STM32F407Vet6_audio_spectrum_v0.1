/**
  * @file    xpt2046.h
  * @brief   XPT2046 触摸屏 SPI 驱动（纯软件 SPI，不占用硬件 SPI2）
  *          无外部依赖，仅依赖 CubeMX 已生成的 T_* 引脚宏（main.h）
  */
#ifndef __XPT2046_H
#define __XPT2046_H

#include "main.h"

/* 触摸是否按下：IRQ 低电平有效 */
#define TP_PRESSED()    (HAL_GPIO_ReadPin(T_IRQ_GPIO_Port, T_IRQ_Pin) == GPIO_PIN_RESET)

#define TP_CS_L()       HAL_GPIO_WritePin(T_CS_GPIO_Port,  T_CS_Pin,  GPIO_PIN_RESET)
#define TP_CS_H()       HAL_GPIO_WritePin(T_CS_GPIO_Port,  T_CS_Pin,  GPIO_PIN_SET)
#define TP_CLK_L()      HAL_GPIO_WritePin(T_CLK_GPIO_Port, T_CLK_Pin, GPIO_PIN_RESET)
#define TP_CLK_H()      HAL_GPIO_WritePin(T_CLK_GPIO_Port, T_CLK_Pin, GPIO_PIN_SET)
#define TP_DIN_L()      HAL_GPIO_WritePin(T_DIN_GPIO_Port, T_DIN_Pin, GPIO_PIN_RESET)
#define TP_DIN_H()      HAL_GPIO_WritePin(T_DIN_GPIO_Port, T_DIN_Pin, GPIO_PIN_SET)
#define TP_DO_READ()    HAL_GPIO_ReadPin(T_DO_GPIO_Port,   T_DO_Pin)

/* 屏幕分辨率（与显示驱动一致） */
#define TP_LCD_W        320
#define TP_LCD_H        480

void TP_Init(void);                     /* 驱动初始化（从 CubeMX 配置读引脚，无需再初始化GPIO） */
void TP_Read_XY(uint16_t *raw_x, uint16_t *raw_y);  /* 读一次原始ADC坐标（12bit） */
uint8_t TP_Wait_Until_Pressed(void);    /* 阻塞等待按下，返回0成功 */
#define TP_Sample()     TP_Read_XY

#endif /* __XPT2046_H */