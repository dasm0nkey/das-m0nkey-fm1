// src/fm1_hw_main.c — M-VAVE FM-1 hardware entry point using felucca-bsp
#include <stdint.h>
#include <stdbool.h>

#include "synth.h"
#include "oled_ui.h"
#include "bsp_oled.h"

#include "fm1_sys.h"
#include "fm1_time.h"
#include "fm1_irq.h"
#include "fm1_lcd.h"
#include "fm1_audio.h"
#include "fm1_adc.h"
#include "fm1_input.h"

extern uint32_t _data_start[], _data_end[], _data_load[], _bss_start[], _bss_end[];
extern uint32_t _rt_start[], _rt_end[], _rt_load[];

#define AUDIO_HALF_WORDS   128u   /* 64 stereo frames per DMA half */
#define AUDIO_FRAMES       (AUDIO_HALF_WORDS / 2u)

#define OLED_W             128
#define OLED_H             64

/* RGB565 das.m0nkey palette */
#define COLOR_BG           0x18E3u /* dark grey */
#define COLOR_FG           0xFFFFu /* white */
#define COLOR_RED          0xF800u /* fault indicator */

/* Center the 128x64 UI on the 240x240 ST7789 panel */
#define LCD_OFF_X          ((FM1_LCD_WIDTH - OLED_W) / 2u)   /* 56 */
#define LCD_OFF_Y          ((FM1_LCD_HEIGHT - OLED_H) / 2u)  /* 88 */

/* Stereo Q23 ping-pong buffer in AC79 SRAM */
static int32_t __attribute__((aligned(4))) dma_buf[2u * AUDIO_HALF_WORDS];
static float synth_buf[AUDIO_FRAMES];

/* 1-bit 128x64 framebuffer for oled_ui.c */
static uint8_t oled_fb[(OLED_W * OLED_H) / 8];

/* Cached parameters */
static float knob_grit  = 0.35f;
static float knob_drift = 0.25f;
static float knob_crush = 0.15f;
static float knob_noise = 0.25f;
static int   current_octave = 3;

static float clamp01(float v) {
    if (v < 0.0f) return 0.0f;
    if (v > 1.0f) return 1.0f;
    return v;
}

/* --------------------------------------------------------------------------
 * Minimal 5x7 uppercase+digit font helper (ASCII 32..95)
 * -------------------------------------------------------------------------- */
static uint8_t font_row_mask(char ch, int row) {
    if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    switch (ch) {
        case '0': return (row == 0 || row == 6) ? 0x0E : 0x11;
        case '1': return (row == 1) ? 0x06 : (row == 6 ? 0x0E : 0x04);
        case '2': return (row == 0 || row == 3 || row == 6) ? 0x1E : (row < 3 ? 0x02 : 0x10);
        case '3': return (row == 0 || row == 3 || row == 6) ? 0x1E : 0x02;
        case '4': return (row == 3) ? 0x1F : (row < 3 ? 0x11 : 0x01);
        case '5': return (row == 0 || row == 3 || row == 6) ? 0x1F : (row < 3 ? 0x10 : 0x01);
        case '6': return (row == 0 || row == 3 || row == 6) ? 0x1F : (row < 3 ? 0x10 : 0x11);
        case '7': return (row == 0) ? 0x1F : 0x02;
        case '8': return (row == 0 || row == 3 || row == 6) ? 0x0E : 0x11;
        case '9': return (row == 0 || row == 3 || row == 6) ? 0x1F : (row < 3 ? 0x11 : 0x01);
        case 'A': return (row == 0 || row == 3) ? 0x0E : 0x11;
        case 'B': return (row == 0 || row ==
