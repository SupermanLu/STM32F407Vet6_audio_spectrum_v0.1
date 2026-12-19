#include "lvgl.h"
#include "lcd.h"
#include "stm32f4xx_hal.h"

/* �ֲ���ʾ���壺��320����10�У�RGB565=2�ֽڣ� */
static lv_color_t buf[320 * 10];

/* ����ģ�LVGL ��һƬ�������ɫ���齻���㣬�㸺���Ƹ��� */
void my_disp_flush(lv_disp_drv_t *disp_drv, const lv_area_t *area,
                   lv_color_t *color_p)
{
    int16_t x1 = area->x1, x2 = area->x2;
    int16_t y1 = area->y1, y2 = area->y2;
    uint32_t size = (x2 - x1 + 1) * (y2 - y1 + 1);

    LCD_SetWindows(x1, area->y1, x2, area->y2);      /* 开窗口 */
    Lcd_WriteData_Batch((u16 *)color_p, size);   /* DMA批量发18bit(3字节/像素) */
    lv_disp_flush_ready(disp_drv);               /* �� ������ã�֪ͨ LVGL �������� */
}

/* ��ʾ������ʼ����ע��� LVGL */
void lv_port_disp_init(void)
{
    static lv_disp_draw_buf_t draw_buf;
    static lv_disp_drv_t disp_drv;

    lv_disp_draw_buf_init(&draw_buf, buf, NULL, 320 * 10);
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res   = 320;                    /* ���ֱ��� */
    disp_drv.ver_res   = 480;
    disp_drv.flush_cb  = my_disp_flush;
    disp_drv.draw_buf  = &draw_buf;
    lv_disp_drv_register(&disp_drv);
}