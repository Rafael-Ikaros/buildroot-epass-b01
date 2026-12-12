#pragma once

int bambu_ui_init(void);
void bambu_ui_set_keys_enabled(int enabled);
void bambu_ui_set_rotation(int degrees);
void bambu_ui_set_window_corner(const char *corner);
void bambu_ui_set_camera_expected(int expected);
void bambu_ui_poll(void);   /* 调 lv_timer_handler，主循环里每次调用 */
int bambu_ui_ready(void);
void bambu_ui_deinit(void);
