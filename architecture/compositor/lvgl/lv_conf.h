/* lv_conf.h: ZeroLag OS ke liye LVGL ki chhoti config. Jo yahan nahi, wo LVGL ka default. */
#ifndef LV_CONF_H
#define LV_CONF_H

#define LV_COLOR_FORMAT_DEFAULT LV_COLOR_FORMAT_XRGB8888   /* zl-display ka format */
#define LV_USE_OS LV_OS_NONE              /* ek hi thread, apna event loop */
#define LV_MEM_SIZE (512 * 1024)
#define LV_USE_LOG 0
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20
#define LV_BUILD_EXAMPLES 0
#define LV_BUILD_DEMOS 0
#define LV_USE_THEME_DEFAULT 1

#endif
