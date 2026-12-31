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

#define AUDIO_HALF_WORDS   512u   /* 256 stereo frames per DMA half (~5.8 ms) */
#define AUDIO_FRAMES       (AUDIO_HALF_WORDS / 2u)

#define OLED_W             128
#define OLED_H             64

/* RGB565 das.m0nkey palette */
#define COLOR_BG           0x18E3u /* dark grey */
#define COLOR_FG           0xFFFFu /* white */
#define COLOR_RED          0xF800u /* fault indicator */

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
static float knob_cutoff = 0.85f; /* Hallway low-pass filter (0.0 muffled -> 1.0 open) */
static float knob_ratio  = 0.15f; /* FM ratio (~1.02x, right near your warm electric hum) */
static float knob_ring = 0.0f; /* Clean/bypassed at boot */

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
 * bsp_oled.h implementation -> ST7789 via felucca-bsp fm1_lcd.h (2x scaled)
 * -------------------------------------------------------------------------- */
void bsp_oled_clear(void) {
    for (uint32_t i = 0; i < sizeof(oled_fb); i++)
        oled_fb[i] = 0;
}

void bsp_oled_flush(void) {
    /* 128x64 scaled 2x = 256x128; center horizontally in 240px by skipping 4px per side */
    static uint16_t line_buf[FM1_LCD_WIDTH];
    const uint32_t y_off = (FM1_LCD_HEIGHT - (OLED_H * 2u)) / 2u; /* 56 */

    for (int y = 0; y < OLED_H; y++) {
        for (int x = 0; x < 120; x++) {
            uint16_t col = fb_get_pixel(x + 4, y) ? COLOR_FG : COLOR_BG;
            line_buf[x * 2]     = col;
            line_buf[x * 2 + 1] = col;
        }
        /* Draw each scaled row twice vertically */
        fm1_lcd_blit(0u, y_off + (uint32_t)(y * 2),     FM1_LCD_WIDTH, 1u, line_buf, FM1_LCD_WIDTH);
        fm1_lcd_blit(0u, y_off + (uint32_t)(y * 2 + 1), FM1_LCD_WIDTH, 1u, line_buf, FM1_LCD_WIDTH);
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
 * Audio DMA ISR (stereo int32 Q23) — Step 1: silent test
 * -------------------------------------------------------------------------- */
extern void isr_alnk0(void);

void fm1_alnk0_irq(void) {
    uint8_t p = fm1_audio_pending();
    if (p & 0x70u) fm1_audio_ack_aux(p);

    if (p & FM1_AUDIO_HALF) {
        uint32_t half = fm1_audio_free_half();
        int32_t *dst  = &dma_buf[half * AUDIO_HALF_WORDS];

        synth_process(synth_buf, AUDIO_FRAMES);

        for (uint32_t i = 0; i < AUDIO_FRAMES; i++) {
            float s = synth_buf[i];
            if (s > 1.0f)  s = 1.0f;
            if (s < -1.0f) s = -1.0f;

            /* Safe Q23 headroom (~ -26 dB) to prevent clipping */
            int32_t q23 = (int32_t)(s * 419430.0f);
            dst[i * 2u]      = q23;
            dst[i * 2u + 1u] = q23;
        }

        fm1_audio_ack_half();
    }
}
        /* Convert float (-1..1) to Q23 signed 24-bit in int32 */

/* --------------------------------------------------------------------------
 * Fault Handler (required by fm1_irq.h) — red screen + reboot on crash
 * -------------------------------------------------------------------------- */
static void fm1_fault(const fm1_crash_t *c) {
    (void)c;
    fm1_lcd_backlight(1);
    fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, COLOR_RED);
    fm1_delay_ms(1500);
    fm1_reboot();
}
static void update_key_leds(void) {
    /* Light OCT- (0) when above min octave, OCT+ (1) when below max octave */
    fm1_led_key(FM1_BTN_OCT_DOWN, current_octave > 1 ? 1 : 0);
    fm1_led_key(FM1_BTN_OCT_UP,   current_octave < 6 ? 1 : 0);

    /* Light pressed note keys (ids 14..40 correspond to keys 0..26) */
    for (uint32_t k = 0; k < 27; k++) {
        uint32_t on = (fm1_in.notes & (1u << k)) ? 1u : 0u;
        fm1_led_key(14u + k, (int)on);
    }
}
/* --------------------------------------------------------------------------
 * Hardware Entry Point (called by crt0.S)
 * -------------------------------------------------------------------------- */
void fm1_cstart(void) {
    uint32_t *s, *d;

    fm1_time_init();
    fm1_wdt_arm(0x0D);
    fm1_irq_init();

    for (d = _bss_start; d < _bss_end; d++)
        *d = 0;
    for (s = _data_load, d = _data_start; d < _data_end; s++, d++)
        *d = *s;
    for (s = _rt_load, d = _rt_start; d < _rt_end; s++, d++)
        *d = *s;

    fm1_lcd_init();
    fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, COLOR_BG);
    fm1_lcd_backlight(1);

    fm1_input_init();

    /* Safety net 1: Hold OCT- + OCT+ at power-on to enter mask-ROM UBOOT.
       Call fm1_input_scan() a few times so the 2-frame debounce latches fm1_in.buttons. */
    for (int i = 0; i < 4; i++) {
        fm1_input_scan();
    }
    const uint32_t uboot_mask = (1u << FM1_BTN_OCT_DOWN) | (1u << FM1_BTN_OCT_UP);
    if ((fm1_in.buttons & uboot_mask) == uboot_mask) {
        fm1_enter_uboot();
    }

    fm1_adc_init();

    synth_init();
    synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);

    oled_ui_show_splash();

    int rc = fm1_audio_init(dma_buf, AUDIO_HALF_WORDS, isr_alnk0, 3);
 if (rc != 0) {
     /* Solid YELLOW screen = fm1_audio_init() returned an error */
     fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, 0xFFE0u);
     while (1) { fm1_wdt_feed(); }
 }

 /* Solid BLUE screen for 1.5s = fm1_audio_init() succeeded, about to enable IRQs */
 fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, 0x001Fu);
 fm1_delay_ms(1500);

 fm1_irq_enable_all();

    /* Clear background cleanly before main loop */
    fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, COLOR_BG);

    uint32_t ui_ticks = 0;

    while (1) {
        fm1_wdt_feed();

        /* Poll the 11x6 key, button, and encoder matrix */
        fm1_input_scan();

        /* Note keys (bits 0..26 = F3..G5) toggle latched voices */
        uint32_t note_edges = fm1_input_note_edges();
        if (note_edges) {
            for (int k = 0; k < 27; k++) {
                if (note_edges & (1u << k)) {
                    uint8_t midi_note = (uint8_t)((current_octave * 12) + 17 + k);
                    synth_toggle_note(midi_note);
                }
            }
        }

       /* Safety net 2: Hold OCT- + OCT+ together while running to enter UBOOT */
        if ((fm1_in.buttons & uboot_mask) == uboot_mask) {
            fm1_enter_uboot();
        }
        /* Buttons: OCT-, OCT+, and button 2 as CLEAR ALL */
        uint32_t released = 0;
        uint32_t btn_edges = fm1_input_edges(&released);
        (void)released;

       

        if (btn_edges & (1u << FM1_BTN_OCT_DOWN)) {
            if (current_octave > 1) current_octave--;
        }
        if (btn_edges & (1u << FM1_BTN_OCT_UP)) {
            if (current_octave < 6) current_octave++;
        }
        if (btn_edges & (1u << 2)) {
            synth_clear_all();
        }

        /* Encoders 0..3 -> Grit, Drift, Crush, Noise */
        int32_t d0 = fm1_enc_take(0);
        int32_t d1 = fm1_enc_take(1);
        int32_t d2 = fm1_enc_take(2);
        int32_t d3 = fm1_enc_take(3);
        if (d0 || d1 || d2 || d3) {
            knob_grit  = clamp01(knob_grit  + (float)d0 * 0.05f);
            knob_drift = clamp01(knob_drift + (float)d1 * 0.05f);
            knob_crush = clamp01(knob_crush + (float)d2 * 0.05f);
            knob_noise = clamp01(knob_noise + (float)d3 * 0.05f);
            synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);
        }
        /* Encoders 4..5 -> Hallway Low-Pass Cutoff & FM Ratio */
        int32_t d4 = fm1_enc_take(4);
        int32_t d5 = fm1_enc_take(5);
        if (d4 || d5) {
            knob_cutoff = clamp01(knob_cutoff + (float)d4 * 0.05f);
            knob_ratio  = clamp01(knob_ratio  + (float)d5 * 0.05f);
            synth_set_extra_params(knob_cutoff, knob_ratio);
        }
        /* Also allow MASTER pot (PB6) to live-adjust grit if moved */
        int32_t master_raw = fm1_adc_read(FM1_ADC_MASTER);
        if (master_raw >= 0) {
            knob_grit = (float)master_raw / 1023.0f;
            synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);
        }
            update_key_leds();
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
                       knob_cutoff, knob_ratio, knob_ring,
                       synth_is_burst_active(), current_octave);
        }
    }
}
