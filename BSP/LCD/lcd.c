/**********************************************************************************
 * QDtech ILI9488 3.5" SPI TFT LCD driver - STM32 HAL library version
 * Ported from QDtech standard peripheral library demo (V1.0, 2018/08/09)
 * Original: www.qdtft.com / www.lcdwiki.com (for study use only)
 *
 * Porting notes:
 *   - SPI1 and control GPIOs are initialized by CubeMX (MX_SPI1_Init/MX_GPIO_Init),
 *     so SPI1_Init()/LCD_GPIOInit() of the original demo are removed.
 *   - SPI_WriteByte() -> HAL_SPI_Transmit() (blocking)
 *   - delay_ms()      -> HAL_Delay()
 **********************************************************************************/
#include "lcd.h"
#include "stdlib.h"
#include "spi.h"	 /* HAL: hspi1 */

/* LCD parameters */
_lcd_dev lcddev;

/* Pen color, background color */
u16 POINT_COLOR = 0x0000, BACK_COLOR = 0xFFFF;
u16 DeviceCode;

/*****************************************************************************
 * @name       :static void LCD_SPI_WriteByte(u8 data)
 * @function   :Send one byte over SPI1 (blocking)
 * @parameters :data:byte to send
 * @retvalue   :None
******************************************************************************/
static void LCD_SPI_WriteByte(u8 data)
{
	HAL_SPI_Transmit(&hspi1, &data, 1, 0xFFFF);
}

/*****************************************************************************
 * @name       :void LCD_WR_REG(u8 data)
 * @function   :Write an 8-bit command to the LCD screen
 * @parameters :data:Command value to be written
 * @retvalue   :None
******************************************************************************/
void LCD_WR_REG(u8 data)
{
	LCD_CS_CLR;
	LCD_RS_CLR;
	LCD_SPI_WriteByte(data);
	LCD_CS_SET;
}

/*****************************************************************************
 * @name       :void LCD_WR_DATA(u8 data)
 * @function   :Write an 8-bit data to the LCD screen
 * @parameters :data:data value to be written
 * @retvalue   :None
******************************************************************************/
void LCD_WR_DATA(u8 data)
{
	LCD_CS_CLR;
	LCD_RS_SET;
	LCD_SPI_WriteByte(data);
	LCD_CS_SET;
}

/*****************************************************************************
 * @name       :void LCD_WriteReg(u8 LCD_Reg, u16 LCD_RegValue)
 * @function   :Write data into registers
 * @parameters :LCD_Reg:Register address
                LCD_RegValue:Data to be written
 * @retvalue   :None
******************************************************************************/
void LCD_WriteReg(u8 LCD_Reg, u16 LCD_RegValue)
{
	LCD_WR_REG(LCD_Reg);
	LCD_WR_DATA(LCD_RegValue);
}

/*****************************************************************************
 * @name       :void LCD_WriteRAM_Prepare(void)
 * @function   :Write GRAM
 * @parameters :None
 * @retvalue   :None
******************************************************************************/
void LCD_WriteRAM_Prepare(void)
{
	LCD_WR_REG(lcddev.wramcmd);
}

/*****************************************************************************
 * @name       :void Lcd_WriteData_16Bit(u16 Data)
 * @function   :Write a 16-bit RGB565 pixel (converted to 18bit, 3 bytes)
 * @parameters :Data:pixel color to be written
 * @retvalue   :None
******************************************************************************/
void Lcd_WriteData_16Bit(u16 Data)
{
	u8 buf[3];
	buf[0] = (Data >> 8) & 0xF8;	/* RED   */
	buf[1] = (Data >> 3) & 0xFC;	/* GREEN */
	buf[2] = (Data << 3);			/* BLUE  */
	LCD_CS_CLR;
	LCD_RS_SET;
	HAL_SPI_Transmit(&hspi1, buf, 3, 0xFFFF);
	LCD_CS_SET;
}

/*****************************************************************************
 * @name       :void Lcd_WriteData_Batch(u16 *color, u32 n)
 * @function   :Send a block of RGB565 pixels via DMA as 18bit (3 bytes/pixel)
 * @parameters :color:pixel array(RGB565), n:number of pixels
 * @retvalue   :None
 * @note       :屏保持0x66(18bit), 这里把RGB565抬成18bit三字节, 与Lcd_WriteData_16Bit一致
******************************************************************************/
static u8 dmaBuf[320 * 10 * 3];   /* 单条显示缓冲转出的18bit字节 */

void Lcd_WriteData_Batch(u16 *color, u32 n)
{
	u32 i;
	for (i = 0; i < n; i++) {
		dmaBuf[i * 3]     = (color[i] >> 8) & 0xF8;   /* R */
		dmaBuf[i * 3 + 1] = (color[i] >> 3) & 0xFC;   /* G */
		dmaBuf[i * 3 + 2] = (u8)(color[i] << 3);       /* B */
	}
	LCD_CS_CLR;
	LCD_RS_SET;
	HAL_SPI_Transmit(&hspi1, dmaBuf, n * 3, 1000);
	LCD_CS_SET;
}

/*****************************************************************************
 * @name       :void LCD_DrawPoint(u16 x,u16 y)
 * @function   :Write a pixel data at a specified location
 * @parameters :x:the x coordinate of the pixel
                y:the y coordinate of the pixel
 * @retvalue   :None
******************************************************************************/
void LCD_DrawPoint(u16 x,u16 y)
{
	LCD_SetCursor(x,y);	/* set cursor position */
	Lcd_WriteData_16Bit(POINT_COLOR);
}

/*****************************************************************************
 * @name       :void LCD_Clear(u16 Color)
 * @function   :Full screen filled LCD screen
 * @parameters :Color:Filled color
 * @retvalue   :None
******************************************************************************/
void LCD_Clear(u16 Color)
{
	unsigned int i,m;
	LCD_SetWindows(0,0,lcddev.width-1,lcddev.height-1);
	LCD_CS_CLR;
	LCD_RS_SET;
	for(i=0;i<lcddev.height;i++)
	{
		for(m=0;m<lcddev.width;m++)
		{
			Lcd_WriteData_16Bit(Color);
		}
	}
	LCD_CS_SET;
}

/*****************************************************************************
 * @name       :void LCD_ClearFast(u16 Color)
 * @function   :Fast full screen clear, row by row batch send
 * @parameters :Color:Filled color
 * @note       :LCD_Clear 逐点发送(153600 点约 1s)；这里按行走 Lcd_WriteData_Batch,
 *              全屏约 0.15s。启动时的白屏等待主要靠它缩短。
 *              lcddev.width 最大 480(横屏)，line[] 按 480 开。
 ******************************************************************************/
void LCD_ClearFast(u16 Color)
{
	static u16 line[480];
	unsigned int i;
	for(i=0;i<lcddev.width && i<480;i++)
	{
		line[i]=Color;
	}
	LCD_SetWindows(0,0,lcddev.width-1,lcddev.height-1);
	for(i=0;i<lcddev.height;i++)
	{
		Lcd_WriteData_Batch(line,lcddev.width);
	}
}

/*****************************************************************************
 * @name       :void LCD_RESET(void)
 * @function   :Reset LCD screen
 * @parameters :None
 * @retvalue   :None
******************************************************************************/
void LCD_RESET(void)
{
	LCD_RST_CLR;
	HAL_Delay(100);
	LCD_RST_SET;
	HAL_Delay(50);
}

/*****************************************************************************
 * @name       :void LCD_Init(void)
 * @function   :Initialization LCD screen
 * @parameters :None
 * @retvalue   :None
 * @note       :SPI1 and GPIOs are already initialized by CubeMX before this.
******************************************************************************/
void LCD_Init(void)
{
	LCD_RESET();	/* LCD reset */
	//************* ILI9488 init sequence **********//
	LCD_WR_REG(0XF7);
	LCD_WR_DATA(0xA9);
	LCD_WR_DATA(0x51);
	LCD_WR_DATA(0x2C);
	LCD_WR_DATA(0x82);
	LCD_WR_REG(0xC0);
	LCD_WR_DATA(0x11);
	LCD_WR_DATA(0x09);
	LCD_WR_REG(0xC1);
	LCD_WR_DATA(0x41);
	LCD_WR_REG(0XC5);
	LCD_WR_DATA(0x00);
	LCD_WR_DATA(0x0A);
	LCD_WR_DATA(0x80);
	LCD_WR_REG(0xB1);
	LCD_WR_DATA(0xB0);
	LCD_WR_DATA(0x11);
	LCD_WR_REG(0xB4);
	LCD_WR_DATA(0x02);
	LCD_WR_REG(0xB6);
	LCD_WR_DATA(0x02);
	LCD_WR_DATA(0x42);
	LCD_WR_REG(0xB7);
	LCD_WR_DATA(0xc6);
	LCD_WR_REG(0xBE);
	LCD_WR_DATA(0x00);
	LCD_WR_DATA(0x04);
	LCD_WR_REG(0xE9);
	LCD_WR_DATA(0x00);
	LCD_WR_REG(0x36);
	LCD_WR_DATA((1<<3)|(0<<7)|(1<<6)|(1<<5));
	LCD_WR_REG(0x3A);
	LCD_WR_DATA(0x66);	/* 18bit，已验证稳定显示（配合逐点Lcd_WriteData_16Bit） */
	LCD_WR_REG(0xE0);
	LCD_WR_DATA(0x00);
	LCD_WR_DATA(0x07);
	LCD_WR_DATA(0x10);
	LCD_WR_DATA(0x09);
	LCD_WR_DATA(0x17);
	LCD_WR_DATA(0x0B);
	LCD_WR_DATA(0x41);
	LCD_WR_DATA(0x89);
	LCD_WR_DATA(0x4B);
	LCD_WR_DATA(0x0A);
	LCD_WR_DATA(0x0C);
	LCD_WR_DATA(0x0E);
	LCD_WR_DATA(0x18);
	LCD_WR_DATA(0x1B);
	LCD_WR_DATA(0x0F);
	LCD_WR_REG(0XE1);
	LCD_WR_DATA(0x00);
	LCD_WR_DATA(0x17);
	LCD_WR_DATA(0x1A);
	LCD_WR_DATA(0x04);
	LCD_WR_DATA(0x0E);
	LCD_WR_DATA(0x06);
	LCD_WR_DATA(0x2F);
	LCD_WR_DATA(0x45);
	LCD_WR_DATA(0x43);
	LCD_WR_DATA(0x02);
	LCD_WR_DATA(0x0A);
	LCD_WR_DATA(0x09);
	LCD_WR_DATA(0x32);
	LCD_WR_DATA(0x36);
	LCD_WR_DATA(0x0F);
	LCD_WR_REG(0x11);	/* sleep out */
	HAL_Delay(120);
	LCD_WR_REG(0x29);	/* display on */

	LCD_direction(USE_HORIZONTAL);	/* set display direction */
	/* 背光不再由 GPIO 控制:PA1 已复用为 TIM2_CH2 PWM 输出,
	   亮度由上层写 PWM 比较值(CCR)调节 */
	LCD_ClearFast(WHITE);	/* clear screen（快速版，启动不等白屏）*/
}

/*****************************************************************************
 * @name       :void LCD_SetWindows(u16 xStar, u16 yStar,u16 xEnd,u16 yEnd)
 * @function   :Setting LCD display window
 * @parameters :xStar:the beginning x coordinate of the LCD display window
								yStar:the beginning y coordinate of the LCD display window
								xEnd:the ending x coordinate of the LCD display window
								yEnd:the ending y coordinate of the LCD display window
 * @retvalue   :None
******************************************************************************/
void LCD_SetWindows(u16 xStar, u16 yStar,u16 xEnd,u16 yEnd)
{
	LCD_WR_REG(lcddev.setxcmd);
	LCD_WR_DATA(xStar>>8);
	LCD_WR_DATA(0x00FF&xStar);
	LCD_WR_DATA(xEnd>>8);
	LCD_WR_DATA(0x00FF&xEnd);

	LCD_WR_REG(lcddev.setycmd);
	LCD_WR_DATA(yStar>>8);
	LCD_WR_DATA(0x00FF&yStar);
	LCD_WR_DATA(yEnd>>8);
	LCD_WR_DATA(0x00FF&yEnd);

	LCD_WriteRAM_Prepare();	/* start write to GRAM */
}

/*****************************************************************************
 * @name       :void LCD_SetCursor(u16 Xpos, u16 Ypos)
 * @function   :Set coordinate value
 * @parameters :Xpos:the x coordinate of the pixel
								Ypos:the y coordinate of the pixel
 * @retvalue   :None
******************************************************************************/
void LCD_SetCursor(u16 Xpos, u16 Ypos)
{
	LCD_SetWindows(Xpos,Ypos,Xpos,Ypos);
}

/*****************************************************************************
 * @name       :void LCD_direction(u8 direction)
 * @function   :Setting the display direction of LCD screen
 * @parameters :direction:0-0 degree
                          1-90 degree
													2-180 degree
													3-270 degree
 * @retvalue   :None
******************************************************************************/
void LCD_direction(u8 direction)
{
	lcddev.setxcmd=0x2A;
	lcddev.setycmd=0x2B;
	lcddev.wramcmd=0x2C;
	switch(direction){
		case 0:
			lcddev.width=LCD_W;
			lcddev.height=LCD_H;
			LCD_WriteReg(0x36,(1<<3)|(0<<6)|(0<<7));//BGR==1,MY==0,MX==0,MV==0
		break;
		case 1:
			lcddev.width=LCD_H;
			lcddev.height=LCD_W;
			LCD_WriteReg(0x36,(1<<3)|(0<<7)|(1<<6)|(1<<5));//BGR==1,MY==1,MX==0,MV==1
		break;
		case 2:
			lcddev.width=LCD_W;
			lcddev.height=LCD_H;
			LCD_WriteReg(0x36,(1<<3)|(1<<6)|(1<<7));//BGR==1,MY==0,MX==0,MV==0
		break;
		case 3:
			lcddev.width=LCD_H;
			lcddev.height=LCD_W;
			LCD_WriteReg(0x36,(1<<3)|(1<<7)|(1<<5));//BGR==1,MY==1,MX==0,MV==1
		break;
		default:break;
	}
}
