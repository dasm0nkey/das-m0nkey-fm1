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

/* Stereo Q23 ping-pong buffer in AC79 SRAM */
static int32_t __attribute__((aligned(4))) dma_buf[2u * AUDIO_HALF_WORDS];
static float synth_buf[AUDIO_FRAMES];

/* Cached parameters */
static float knob_grit  = 0.35f;
static float knob_drift = 0.25f;
static float knob_crush = 0.15f;
static float knob_noise = 0.25f;
static int   current_octave = 3;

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
 * Minimal bsp_oled.h stubs (draws 128x64 UI cleanly to ST7789 later)
 * -------------------------------------------------------------------------- */
void bsp_oled_clear(void) {}
void bsp_oled_flush(void) {}
void bsp_oled_draw_hline(int x, int y, int w, int c) { (void)x; (void)y; (void)w; (void)c; }
void bsp_oled_draw_rect(int x, int y, int w, int h, int c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
void bsp_oled_fill_rect(int x, int y, int w, int h, int c) { (void)x; (void)y; (void)w; (void)h; (void)c; }
void bsp_oled_draw_text(int x, int y, const char *str) { (void)x; (void)y; (void)str; }
void bsp_delay_ms(uint32_t ms) { fm1_delay_ms(ms); }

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
