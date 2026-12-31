// wasm_main.c — bridges synth.c & oled_ui.c to Emscripten / WebAssembly
#include <emscripten.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "synth.h"
#include "oled_ui.h"

// 128x64 monochrome framebuffer (1 byte per pixel for easy JS canvas drawing)
static uint8_t fb[128 * 64];
static float   audio_buf[1024];
static float   knobs[4] = { 0.35f, 0.25f, 0.15f, 0.25f };
static int     current_octave = 3;

// --- Mock BSP OLED Primitives ---
void bsp_oled_clear(void) { memset(fb, 0, sizeof(fb)); }
void bsp_oled_flush(void) { /* JS reads fb directly via wasm_get_fb() */ }

void bsp_oled_draw_hline(int x, int y, int w, int c) {
    for (int i = 0; i < w; i++) {
        if (x + i >= 0 && x + i < 128 && y >= 0 && y < 64) {
            fb[y * 128 + (x + i)] = c ? 1 : 0;
        }
    }
}

void bsp_oled_draw_rect(int x, int y, int w, int h, int c) {
    bsp_oled_draw_hline(x, y, w, c);
    bsp_oled_draw_hline(x, y + h - 1, w, c);
    for (int j = 0; j < h; j++) {
        if (y + j >= 0 && y + j < 64) {
            if (x >= 0 && x < 128) fb[(y + j) * 128 + x] = c ? 1 : 0;
            if (x + w - 1 >= 0 && x + w - 1 < 128) fb[(y + j) * 128 + (x + w - 1)] = c ? 1 : 0;
        }
    }
}

void bsp_oled_fill_rect(int x, int y, int w, int h, int c) {
    for (int j = 0; j < h; j++) {
        bsp_oled_draw_hline(x, y + j, w, c);
    }
}

void bsp_oled_draw_text(int x, int y, const char *str) {
    // Placeholder block glyph; swap in felucca-bsp's 5x7 font array if desired
    (void)x; (void)y; (void)str;
}

void bsp_delay_ms(uint32_t ms) { (void)ms; }

// --- Functions Exported to JavaScript ---
EMSCRIPTEN_KEEPALIVE
void wasm_init(void) {
    synth_init();
    synth_set_params(knobs[0], knobs[1], knobs[2], knobs[3]);
    oled_ui_show_splash();
}

EMSCRIPTEN_KEEPALIVE
void wasm_set_knob(int idx, float val) {
    if (idx >= 0 && idx < 4) {
        knobs[idx] = val;
        synth_set_params(knobs[0], knobs[1], knobs[2], knobs[3]);
    }
}

EMSCRIPTEN_KEEPALIVE
void wasm_toggle_key(int key_idx) {
    int midi = ((current_octave + 1) * 12) + key_idx;
    if (midi >= 0 && midi <= 127) {
        synth_toggle_note((uint8_t)midi);
    }
}
EMSCRIPTEN_KEEPALIVE
void wasm_clear_all(void) {
    synth_clear_all();
}
EMSCRIPTEN_KEEPALIVE
void wasm_shift_octave(int delta) {
    current_octave += delta;
    if (current_octave < 1) current_octave = 1;
    if (current_octave > 5) current_octave = 5;
}

EMSCRIPTEN_KEEPALIVE
float *wasm_render_audio(int frames) {
    if (frames > 1024) frames = 1024;
    synth_process(audio_buf, (uint32_t)frames);
    return audio_buf;
}

EMSCRIPTEN_KEEPALIVE
uint8_t *wasm_get_fb(void) {
    bool        active[4];
    const char *names[4];
    float       progress[4];

    for (int i = 0; i < 4; i++) {
        active[i]   = synth_is_voice_active(i);
        names[i]    = synth_get_note_name(i);
        progress[i] = synth_get_loop_progress(i);
    }

    oled_ui_render(
        active,
        names,
        progress,
        knobs[0],
        knobs[1],
        knobs[2],
        knobs[3],
        0.85f, // cutoff
        0.15f, // fm_ratio
        0.0f,  // ring_mod
        synth_is_burst_active(),
        current_octave
    );

    return fb;
}
