// src/fm1_hw_main.c — M-VAVE FM-1 hardware entry point using felucca-bsp
#include <stdint.h>
#include <stdbool.h>

#include "synth.h"
#include "oled_ui.h"
#include "bsp_oled.h"

#include "fm1_sys.h"
#include "fm1_time.h"
#include "fm1_lcd.h"
#include "fm1_audio.h"
#include "fm1_adc.h"

#define AUDIO_HALF_WORDS   128u   /* 64 stereo frames per DMA half */
#define AUDIO_FRAMES       (AUDIO_HALF_WORDS / 2u)

#define OLED_W             128
#define OLED_H             64

/* RGB565 das.m0nkey palette */
#define COLOR_BG           0x18E3u /* dark grey */
#define COLOR_FG           0xFFFFu /* white */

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

/* --------------------------------------------------------------------------
 * Minimal 3x5 / 5x7 uppercase+digit font helper (ASCII 32..95)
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
        case 'B': return (row == 0 || row == 3 || row == 6) ? 0x1E : 0x11;
        case 'C': return (row == 0 || row == 6) ? 0x0E : 0x10;
        case 'D': return (row == 0 || row == 6) ? 0x1E : 0x11;
        case 'E': return (row == 0 || row == 3 || row == 6) ? 0x1F : 0x10;
        case 'F': return (row == 0 || row == 3) ? 0x1F : 0x10;
        case 'G': return (row == 0 || row == 6) ? 0x0E : (row == 3 ? 0x17 : (row < 3 ? 0x10 : 0x11));
        case 'H': return (row == 3) ? 0x1F : 0x11;
        case 'I': return (row == 0 || row == 6) ? 0x0E : 0x04;
        case 'K': return (row == 3) ? 0x18 : (row == 0 || row == 6 ? 0x11 : 0x14);
        case 'L': return (row == 6) ? 0x1F : 0x10;
        case 'M': return (row == 0 || row == 1) ? 0x1B : 0x11;
        case 'N': return (row == 2) ? 0x19 : (row == 4 ? 0x13 : 0x11);
        case 'O': return (row == 0 || row == 6) ? 0x0E : 0x11;
        case 'P': return (row == 0 || row == 3) ? 0x1E : (row < 3 ? 0x11 : 0x10);
        case 'R': return (row == 0 || row == 3) ? 0x1E : 0x11;
        case 'S': return (row == 0 || row == 3 || row == 6) ? 0x0F : (row < 3 ? 0x10 : 0x01);
        case 'T': return (row == 0) ? 0x1F : 0x04;
        case 'U': return (row == 6) ? 0x0E : 0x11;
        case 'V': return (row == 6) ? 0x04 : (row >= 4 ? 0x0A : 0x11);
        case 'W': return (row >= 5) ? 0x1B : 0x11;
        case 'X': return (row == 3) ? 0x04 : (row == 2 || row == 4 ? 0x0A : 0x11);
        case 'Y': return (row == 0 || row == 1) ? 0x11 : 0x04;
        case '.': return (row == 6) ? 0x04 : 0x00;
        case ':': return (row == 2 || row == 5) ? 0x04 : 0x00;
        case '-': return (row == 3) ? 0x0E : 0x00;
        case '#': return (row == 2 || row == 4) ? 0x1F : 0x0A;
        case '/': return (row < 2) ? 0x01 : (row < 4 ? 0x04 : 0x10);
        default:  return 0x00;
    }
}

static inline void fb_set_pixel(int x, int y, int c) {
    if (x < 0 || x >= OLED_W || y < 0 || y >= OLED_H) return;
    uint32_t idx = (uint32_t)(y * OLED_W + x);
    if (c)
        oled_fb[idx >> 3] |= (uint8_t)(1u << (idx & 7u));
    else
        oled_fb[idx >> 3] &= (uint8_t)~(1u << (idx & 7u));
}

static inline int fb_get_pixel(int x, int y) {
    uint32_t idx = (uint32_t)(y * OLED_W + x);
    return (oled_fb[idx >> 3] >> (idx & 7u)) & 1u;
}

/* --------------------------------------------------------------------------
 * bsp_oled.h implementation -> ST7789 via felucca-bsp fm1_lcd.h
 * -------------------------------------------------------------------------- */
void bsp_oled_clear(void) {
    for (uint32_t i = 0; i < sizeof(oled_fb); i++)
        oled_fb[i] = 0;
}

void bsp_oled_flush(void) {
    static uint16_t line_buf[OLED_W];
    for (int y = 0; y < OLED_H; y++) {
        for (int x = 0; x < OLED_W; x++) {
            line_buf[x] = fb_get_pixel(x, y) ? COLOR_FG : COLOR_BG;
        }
        fm1_lcd_blit(LCD_OFF_X, LCD_OFF_Y + (uint32_t)y, OLED_W, 1u, line_buf, OLED_W);
    }
}

void bsp_oled_draw_hline(int x, int y, int w, int c) {
    for (int i = 0; i < w; i++)
        fb_set_pixel(x + i, y, c);
}

void bsp_oled_draw_rect(int x, int y, int w, int h, int c) {
    if (w <= 0 || h <= 0) return;
    bsp_oled_draw_hline(x, y, w, c);
    bsp_oled_draw_hline(x, y + h - 1, w, c);
    for (int j = 0; j < h; j++) {
        fb_set_pixel(x, y + j, c);
        fb_set_pixel(x + w - 1, y + j, c);
    }
}

void bsp_oled_fill_rect(int x, int y, int w, int h, int c) {
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++)
            fb_set_pixel(x + i, y + j, c);
}

void bsp_oled_draw_text(int x, int y, const char *str) {
    if (!str) return;
    int cx = x;
    while (*str) {
        char ch = *str++;
        for (int row = 0; row < 7; row++) {
            uint8_t bits = font_row_mask(ch, row);
            for (int col = 0; col < 5; col++) {
                if (bits & (1u << (4 - col)))
                    fb_set_pixel(cx + col, y + row, 1);
            }
        }
        cx += 6;
    }
}

void bsp_delay_ms(uint32_t ms) {
    fm1_delay_ms(ms);
}

/* --------------------------------------------------------------------------
 * Audio DMA ISR (stereo int32 Q23)
 * -------------------------------------------------------------------------- */
static void audio_isr(void) {
    uint8_t p = fm1_audio_pending();
    if (p & 0x70u) fm1_audio_ack_aux(p);

    uint32_t half = fm1_audio_free_half();
    int32_t *dst  = &dma_buf[half * AUDIO_HALF_WORDS];

    synth_process(synth_buf, AUDIO_FRAMES);

    for (uint32_t i = 0; i < AUDIO_FRAMES; i++) {
        float s = synth_buf[i];
        if (s > 1.0f)  s = 1.0f;
        if (s < -1.0f) s = -1.0f;

        /* Convert float (-1..1) to Q23 signed 24-bit in int32 */
        int32_t q23 = (int32_t)(s * 8388607.0f);
        dst[i * 2u]      = q23;
        dst[i * 2u + 1u] = q23;
    }

    fm1_audio_ack_half();
}

/* --------------------------------------------------------------------------
 * Fault Handler (required by fm1_irq.h)
 * -------------------------------------------------------------------------- */
static void fm1_fault(const fm1_crash_t *c) {
    (void)c;
    while (1) { }
}

/* --------------------------------------------------------------------------
 * Hardware Entry Point (called by crt0.S)
 * -------------------------------------------------------------------------- */
void fm1_cstart(void) {
    fm1_adc_init();
    fm1_lcd_init();

    /* Paint full 240x240 ST7789 background dark grey */
    fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, COLOR_BG);

    synth_init();
    synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);

    oled_ui_show_splash();

    /* Start stereo DMA audio at 44.1 kHz (matches FM1_AUDIO_RATE) */
    int rc = fm1_audio_init(dma_buf, AUDIO_HALF_WORDS, audio_isr, 3);
    (void)rc;

    uint32_t ui_ticks = 0;

    while (1) {
        /* Read MASTER pot (PB6) as a live grit control */
        int32_t master_raw = fm1_adc_read(FM1_ADC_MASTER);
        if (master_raw >= 0) {
            knob_grit = (float)master_raw / 1023.0f;
            synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);
        }

        if (++ui_ticks >= 50u) {
            ui_ticks = 0;
            bool        active[4];
            const char *names[4];
            float       progress[4];
            for (int i = 0; i < 4; i++) {
                active[i]   = synth_is_voice_active(i);
                names[i]    = synth_get_note_name(i);
                progress[i] = synth_get_loop_progress(i);
            }
            oled_ui_render(active, names, progress,
                           knob_grit, knob_drift, knob_crush, knob_noise,
                           synth_is_burst_active(), current_octave);
        }
    }
}
