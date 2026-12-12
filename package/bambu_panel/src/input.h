#pragma once

#include <lvgl/lvgl.h>

/* 打开 /dev/input/event* 里带 KEY_0..KEY_4 的 LRADC 按键，注册成 LVGL 编码器。
 * 返回新建的 indev，失败返回 NULL。 */
lv_indev_t *bambu_input_init(lv_group_t *group);
void bambu_input_deinit(void);
