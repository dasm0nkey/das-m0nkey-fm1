#include "oled_ui.h"
#include "bsp_oled.h"
#include "synth.h"
#ifdef __EMSCRIPTEN__
  #include <stdio.h>
#else
  /* Minimal freestanding snprintf replacement for JieLi pi32v2 (no stdio.h) */
  static int mini_snprintf(char *buf, unsigned int size, const char *fmt, int val) {
      (void)fmt;
      if (size == 0) return 0;
      char tmp[16];
      int  pos = 0;
      unsigned int n = (val < 0) ? (unsigned int)(-val) : (unsigned int)val;
      if (n == 0) {
          tmp[pos++] = '0';
      } else {
          while (n > 0 && pos < 15) {
              tmp[pos++] = (char)('0' + (n % 10u));
              n /= 10u;
          }
      }
      unsigned int out = 0;
      if (val < 0 && out + 1 < size) buf[out++] = '-';
      while (pos > 0 && out + 1 < size) buf[out++] = tmp[--pos];
      buf[out] = '\0';
      return (int)out;
  }
  #define snprintf(buf, size, fmt, ...) mini_snprintf((buf), (size), (fmt), ##__VA_ARGS__)
#endif

// Helper: draw a simple 1-bit bordered progress bar
static void draw_bar(int x, int y, int w, int h, float value) {
    if (value < 0.0f) value = 0.0f;
    if (value > 1.0f) value = 1.0f;

    bsp_oled_draw_rect(x, y, w, h, 1);
    int fill_w = (int)((float)(w - 2) * value);
    if (fill_w > 0) {
        bsp_oled_fill_rect(x + 1, y + 1, fill_w, h - 2, 1);
    }
}

// Helper: draw minimalist geometric eyes (open or blinked shut)
static void draw_monkey_eyes(int cx, int cy, bool blink) {
    if (blink) {
        bsp_oled_draw_hline(cx - 18, cy, 12, 1);
        bsp_oled_draw_hline(cx + 6,  cy, 12, 1);
    } else {
        bsp_oled_draw_rect(cx - 18, cy - 6, 12, 12, 1);
        bsp_oled_fill_rect(cx - 14, cy - 2, 4, 4, 1);

        bsp_oled_draw_rect(cx + 6, cy - 6, 12, 12, 1);
        bsp_oled_fill_rect(cx + 10, cy - 2, 4, 4, 1);
    }
}

// Helper: draw the static frame + handle + partial typed line
static void render_splash_frame(bool blink, const char *typed_line, bool show_cursor) {
    bsp_oled_clear();
    bsp_oled_draw_rect(0, 0, 128, 64, 1);
    draw_monkey_eyes(64, 19, blink);
    bsp_oled_draw_text(22, 34, "das.m0nkey");

    if (typed_line && typed_line[0] != '\0') {
        bsp_oled_draw_text(10, 48, typed_line);
    }

    if (show_cursor) {
        int len = 0;
        while (typed_line && typed_line[len] != '\0') len++;
        bsp_oled_fill_rect(10 + (len * 6), 48, 5, 7, 1);
    }

    bsp_oled_flush();
}

// 1. Animated Late-90s IRC Boot Splash (~2.5 seconds total)
void oled_ui_show_splash(void) {
    const char *msg = "> JOIN #liminal";
    char buf[24] = {0};

    // Open eyes + blinking cursor pause
    render_splash_frame(false, "", true);
    bsp_delay_ms(400);

    // Quick blink
    render_splash_frame(true, "", false);
    bsp_delay_ms(120);
    render_splash_frame(false, "", true);
    bsp_delay_ms(250);

    // Type out "> JOIN #liminal" one character at a time
    for (int i = 0; msg[i] != '\0'; i++) {
        buf[i]     = msg[i];
        buf[i + 1] = '\0';
        render_splash_frame(false, buf, true);
        bsp_delay_ms(75);
    }

    // Final blink + hold before entering the main synth screen
    bsp_delay_ms(250);
    render_splash_frame(true, buf, false);
    bsp_delay_ms(120);
    render_splash_frame(false, buf, true);
    bsp_delay_ms(500);
}

// 2. Main Zero-Menu Runtime Screen (~20 fps refresh)
void oled_ui_render(
    const bool  active_voices[4],
    const char *note_names[4],
    const float loop_progress[4],
    float grit, float drift, float crush, float noise,
    float cutoff, float fm_ratio, float ring_mod,
    bool  data_burst_active,
    int   current_octave
) {
    bsp_oled_clear();

    // --- Top Bar (y = 0..10) ---
    char header[20];
    snprintf(header, sizeof(header), "das.m0nkey O%d", current_octave);
    bsp_oled_draw_text(0, 0, header);

    if (data_burst_active) {
        bsp_oled_draw_text(104, 0, "[TX]");
    }
    bsp_oled_draw_hline(0, 10, 128, 1);

    // --- Middle Band: 4 Asynchronous Tape-Loop Voices (y = 14..42) ---
    for (int i = 0; i < 4; i++) {
        int y = 14 + (i * 7);
        if (active_voices[i]) {
            bsp_oled_draw_text(0, y, note_names[i]);
            draw_bar(24, y + 1, 102, 5, loop_progress[i]);
        } else {
            bsp_oled_draw_text(0, y, "--");
            bsp_oled_draw_rect(24, y + 1, 102, 5, 1);
        }
    }

    bsp_oled_draw_hline(0, 44, 128, 1);

    // --- Bottom Band: All 7 Knob Meters (y = 47..58) ---
    const char *labels[7] = { "G", "D", "C", "N", "CT", "RT", "RM" };
    const float vals[7]   = { grit, drift, crush, noise, cutoff, fm_ratio, ring_mod };

    for (int k = 0; k < 7; k++) {
        int x = 1 + (k * 18);
        bsp_oled_draw_text(x + 2, 47, labels[k]);
        draw_bar(x, 55, 16, 4, vals[k]);
    }
// --- Subtle bottom activity / pulse strip ---
    static uint32_t ui_tick = 0;
    ui_tick++;

    int any_active = 0;
    for (int i = 0; i < 4; i++) {
        if (active_voices[i]) {
            any_active = 1;
            break;
        }
    }
    int burst_active = data_burst_active ? 1 : 0;

    // Thin baseline across the bottom of the OLED (y = 61)
    bsp_oled_draw_hline(0, 61, 128, 1);

    if (any_active || burst_active) {
        // Draw a minimal scanning pulse dot that speeds up during dial-up bursts
        int speed = burst_active ? 5 : 2;
        int px = (int)((ui_tick * speed) % 124);
        int pw = burst_active ? 10 : 4;
        bsp_oled_fill_rect(px, 59, pw, 4, 1);
    }

    // Small corner indicator block that flickers on dial-up bursts
    if (burst_active) {
        bsp_oled_fill_rect(120, 2, 6, 6, 1);
    }
    bsp_oled_flush();
}
   
