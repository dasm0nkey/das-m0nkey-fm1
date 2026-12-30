#ifndef BSP_OLED_H
#define BSP_OLED_H

#include <stdint.h>

void bsp_oled_clear(void);
void bsp_oled_flush(void);
void bsp_oled_draw_hline(int x, int y, int w, int c);
void bsp_oled_draw_rect(int x, int y, int w, int h, int c);
void bsp_oled_fill_rect(int x, int y, int w, int h, int c);
void bsp_oled_draw_text(int x, int y, const char *str);
void bsp_delay_ms(uint32_t ms);

#endif
