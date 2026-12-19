/**
  * @file    lv_port_indev.c
  * @brief   LVGL 触摸输入设备适配（XPT2046）
  *
  * 将 xpt2046 的原始 ADC 坐标映射到屏幕 320x480，并通过 LVGL indev 上报。
  * 方案 A：先用"固定线性映射"，不读 EEPROM 校准参数。
  * 接线确认后若方向/翻转不符，只需调整下方 X/Y 归一化即可。
  */
#include "lvgl.h"
#include "xpt2046.h"

/* 触摸原始值的有效范围（12bit ADC，由四角实测：X左~1800右~220，Y上~150下~1900） */
#define TP_X_MIN    220    /* 对应屏幕右缘 */
#define TP_X_MAX    1800   /* 对应屏幕左缘 */
#define TP_Y_MIN    150    /* 对应屏幕上缘 */
#define TP_Y_MAX    1900   /* 对应屏幕下缘 */

/**
  * @brief  LVGL 每次轮询都会调用此回调读一次触摸。
  * @param  indev_drv  输入设备驱动
  * @param  data       输出：把坐标和按压状态填进去
  */
static void touchpad_read_cb(lv_indev_drv_t *indev_drv, lv_indev_data_t *data)
{
    data->point.x = 0;
    data->point.y = 0;
    data->state = LV_INDEV_STATE_RELEASED;

    if (TP_PRESSED() == 0) {
        /* 未按下 */
        return;
    }

    uint16_t rx = 0, ry = 0;
    TP_Read_XY(&rx, &ry);

    /* 固定线性映射到屏幕坐标（X轴方向实测相反，故翻转） */
    int32_t x = (int32_t)(rx - TP_X_MAX) * TP_LCD_W / (TP_X_MIN - TP_X_MAX);
    int32_t y = (int32_t)(ry - TP_Y_MIN) * TP_LCD_H / (TP_Y_MAX - TP_Y_MIN);

    /* 越界保护 */
    if (x < 0) x = 0; if (x >= TP_LCD_W) x = TP_LCD_W - 1;
    if (y < 0) y = 0; if (y >= TP_LCD_H) y = TP_LCD_H - 1;

    data->point.x = (lv_coord_t)x;
    data->point.y = (lv_coord_t)y;
    data->state = LV_INDEV_STATE_PRESSED;
}

/* 注册触摸为 LVGL 指针输入设备，需在 lv_init() 之后调用 */
void lv_port_indev_init(void)
{
    static lv_indev_drv_t indev_drv;

    TP_Init();                                   /* 必须先开DWT微秒延时，否则TP_Read_XY卡死 */

    lv_indev_drv_init(&indev_drv);               /* 初始化驱动结构 */
    indev_drv.type     = LV_INDEV_TYPE_POINTER;  /* 指针型（触摸/鼠标） */
    indev_drv.read_cb  = touchpad_read_cb;       /* 回调：读坐标 */
    lv_indev_drv_register(&indev_drv);           /* 注册 */
}