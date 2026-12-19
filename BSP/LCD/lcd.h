/**********************************************************************************
 * QDtech ILI9488 3.5" SPI TFT LCD driver - STM32 HAL library version
 * Ported from QDtech standard peripheral library demo (V1.0, 2018/08/09)
 * Original: www.qdtft.com / www.lcdwiki.com (for study use only)
 *
 * Hardware connection (this project, configured by CubeMX):
 *   SPI1: SCK=PA5, MISO=PA6, MOSI=PA7
 *   LCD_LED  PA1  backlight (also can be PWM)
 *   LCD_RSET PA2  reset
 *   LCD_D    PA3  data/command select (DC/RS)
 *   LCD_CS   PA4  chip select
 **********************************************************************************/
#ifndef __LCD_H
#define __LCD_H
#include "main.h"	 /* HAL: provides GPIO pin macros */
#include "stdlib.h"

/* Type defines (HAL lib has no u8/u16/u32) */
typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

/* LCD parameters */
typedef struct
{
	u16 width;			/* LCD width  */
	u16 height;			/* LCD height */
	u16 id;				/* LCD ID     */
	u8  dir;			/* direction: 0 portrait, 1 landscape */
	u16	 wramcmd;		/* start write GRAM command */
	u16  setxcmd;		/* set x window command */
	u16  setycmd;		/* set y window command */
}_lcd_dev;

/* LCD dev */
extern _lcd_dev lcddev;

/* User config: rotation 0-0deg, 1-90deg, 2-180deg, 3-270deg
 * 本工程用横屏 480x320（1 = 90°）。若画面上下颠倒，改成 3（270°）*/
#define USE_HORIZONTAL  	 1

/* LCD size */
#define LCD_W 320
#define LCD_H 480

/* Colors used by draw functions */
extern u16  POINT_COLOR;	/* default black */
extern u16  BACK_COLOR;		/* default white */

////////////////////////////////////////////////////////////////////
//-----------------LCD port define (HAL, pins from main.h)----------------

/* ---- 本工程引脚名兼容（CubeMX 标签与参考工程 02-lcd 不同）----
 * 复位脚：本工程标签是 LCD_REST，驱动原写法是 LCD_RSET */
#ifndef LCD_RSET_Pin
#define LCD_RSET_Pin        LCD_REST_Pin
#define LCD_RSET_GPIO_Port  LCD_REST_GPIO_Port
#endif

/* 片选脚：优先用 CubeMX 里命名了 LCD_CS 的脚；
 * 本工程 CubeMX 漏配了 CS，按参考工程 02-lcd 的接法默认落到 PA4：
 *  - 若你的 CS 飞线接 PA4 -> 正好修好白屏；
 *  - 若模块 CS 已硬件接地 -> 驱动 PA4 无害（本工程 PA4 无其他用途）；
 *  - 若 CS 接的是别的脚 -> 在 CubeMX 里给该脚命名 LCD_CS 即可自动覆盖 */
#ifndef LCD_CS_Pin
#define LCD_CS_Pin        GPIO_PIN_4
#define LCD_CS_GPIO_Port  GPIOA
#endif
#define LCD_CS_SET   HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_SET)
#define LCD_CS_CLR   HAL_GPIO_WritePin(LCD_CS_GPIO_Port, LCD_CS_Pin, GPIO_PIN_RESET)

#define	LCD_RS_SET   HAL_GPIO_WritePin(LCD_DC_GPIO_Port,   LCD_DC_Pin,   GPIO_PIN_SET)
#define	LCD_RS_CLR   HAL_GPIO_WritePin(LCD_DC_GPIO_Port,   LCD_DC_Pin,   GPIO_PIN_RESET)
#define	LCD_RST_SET  HAL_GPIO_WritePin(LCD_RSET_GPIO_Port,LCD_RSET_Pin,GPIO_PIN_SET)
#define	LCD_RST_CLR  HAL_GPIO_WritePin(LCD_RSET_GPIO_Port,LCD_RSET_Pin,GPIO_PIN_RESET)
/* 背光 LED(PA1) 已复用为 TIM2_CH2 PWM,GPIO 控制宏已移除,亮度走 __HAL_TIM_SET_COMPARE */

/* Color defines */
#define WHITE       0xFFFF
#define BLACK      	0x0000
#define BLUE       	0x001F
#define BRED        0XF81F
#define GRED 			 	0XFFE0
#define GBLUE			 	0X07FF
#define RED         0xF800
#define MAGENTA     0xF81F
#define GREEN       0x07E0
#define CYAN        0x7FFF
#define YELLOW      0xFFE0
#define BROWN 			0XBC40	/* brown   */
#define BRRED 			0XFC07	/* brick red */
#define GRAY  			0X8430	/* gray    */
/* GUI colors */
#define DARKBLUE      	 0X01CF	/* dark blue   */
#define LIGHTBLUE      	 0X7D7C	/* light blue  */
#define GRAYBLUE       	 0X5458	/* gray blue   */

#define LIGHTGREEN     	0X841F	/* light green */
#define LIGHTGRAY     0XEF5B	/* light gray  */
#define LGRAY 			 		0XC618	/* light gray (panel bg) */

#define LGRAYBLUE      	0XA651	/* light gray blue */
#define LBBLUE         	0X2B12	/* light blue     */

void LCD_Init(void);
void LCD_DisplayOn(void);
void LCD_DisplayOff(void);
void LCD_Clear(u16 Color);
void LCD_ClearFast(u16 Color);   /* 快速全屏清除：按行批量发送，比 LCD_Clear 快约 10 倍 */
void LCD_SetCursor(u16 Xpos, u16 Ypos);
void LCD_DrawPoint(u16 x,u16 y);
u16  LCD_ReadPoint(u16 x,u16 y);
void LCD_DrawLine(u16 x1, u16 y1, u16 x2, u16 y2);
void LCD_DrawRectangle(u16 x1, u16 y1, u16 x2, u16 y2);
void LCD_SetWindows(u16 xStar, u16 yStar,u16 xEnd,u16 yEnd);

u16 LCD_RD_DATA(void);
void LCD_WriteReg(u8 LCD_Reg, u16 LCD_RegValue);
void LCD_WR_DATA(u8 data);
u16 LCD_ReadReg(u8 LCD_Reg);
void LCD_WriteRAM_Prepare(void);
void LCD_WriteRAM(u16 RGB_Code);
u16 LCD_ReadRAM(void);
u16 LCD_BGR2RGB(u16 c);
void LCD_SetParam(void);
void Lcd_WriteData_16Bit(u16 Data);
void Lcd_WriteData_Batch(u16 *color, u32 n);   /* DMA批量发送RGB565像素块 */
void LCD_direction(u8 direction );

#endif
