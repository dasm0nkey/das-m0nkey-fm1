#include <stdint.h>
#include <stdbool.h>

#include "synth.h"
#include "oled_ui.h"

// BSP headers (adjust names if your felucca-bsp fork uses slightly different paths)
#include "bsp_audio.h"
#include "bsp_input.h"
#include "bsp_oled.h"
#include "bsp_system.h"

#define AUDIO_BLOCK_SIZE 64
#define UI_REFRESH_MS    50   // ~20 fps OLED refresh

#define MIN_OCTAVE 1          // C1 (MIDI 24) - deep bass drones
#define MAX_OCTAVE 5          // C5 (MIDI 72) - glassy high FM chimes

// Shared mono float buffer used inside the audio callback
static float synth_buf[AUDIO_BLOCK_SIZE];

// Cached knob values (0.0 to 1.0) so the UI can draw them without re-reading ADC
static float knob_grit  = 0.35f;
static float knob_drift = 0.25f;
static float knob_crush = 0.15f;
static float knob_noise = 0.25f;

// Current keyboard base octave (3 = C3 / MIDI 48)
static int current_octave = 3;

// -----------------------------------------------------------------------------
// 1. Audio Callback — called continuously by felucca-bsp (44.1 kHz, stereo int16)
// -----------------------------------------------------------------------------
static void app_audio_callback(int16_t *out_stereo, uint32_t frames) {
    uint32_t processed = 0;

    while (processed < frames) {
        uint32_t chunk = (frames - processed > AUDIO_BLOCK_SIZE)
                         ? AUDIO_BLOCK_SIZE
                         : (frames - processed);

        synth_process(synth_buf, chunk);

        for (uint32_t i = 0; i < chunk; i++) {
            float s = synth_buf[i];
            if (s > 1.0f)  s = 1.0f;
            if (s < -1.0f) s = -1.0f;

            int16_t pcm = (int16_t)(s * 32000.0f);
            out_stereo[(processed + i) * 2]     = pcm; // Left
            out_stereo[(processed + i) * 2 + 1] = pcm; // Right
        }

        processed += chunk;
    }
}

// -----------------------------------------------------------------------------
// 2. Input & Knob Polling — called from the main loop (never inside audio IRQ)
// -----------------------------------------------------------------------------
static void app_poll_inputs(void) {
    bsp_event_t ev;

    while (bsp_input_pop_event(&ev)) {
        if (ev.type == BSP_EVENT_KEY_DOWN) {
            if (ev.shift_held && ev.key == BSP_KEY_CLEAR) {
                synth_clear_all();
            } else if (ev.key == BSP_KEY_OCT_DOWN) {
                if (current_octave > MIN_OCTAVE) {
                    current_octave--;
                }
            } else if (ev.key == BSP_KEY_OCT_UP) {
                if (current_octave < MAX_OCTAVE) {
                    current_octave++;
                }
            } else {
                // Map keyboard index using the active base octave (C = (octave + 1) * 12)
                int midi_note = ((current_octave + 1) * 12) + ev.key_index;
                if (midi_note < 0)   midi_note = 0;
                if (midi_note > 127) midi_note = 127;

                synth_toggle_note((uint8_t)midi_note);
            }
        }
    }

    // Read the 4 knobs normalized from 0.0 to 1.0
    knob_grit  = bsp_adc_get_normalized(0); // Knob 1: FM Grit
    knob_drift = bsp_adc_get_normalized(1); // Knob 2: Tape Drift / Wobble
    knob_crush = bsp_adc_get_normalized(2); // Knob 3: Bit-Crush / Sample Drop
    knob_noise = bsp_adc_get_normalized(3); // Knob 4: CRT Noise + Dial-up Bursts

    synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);
}

// -----------------------------------------------------------------------------
// 3. OLED UI Refresh — updates the 128x64 screen at ~20 fps
// -----------------------------------------------------------------------------
static void app_ui_refresh(void) {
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
        knob_grit,
        knob_drift,
        knob_crush,
        knob_noise,
        synth_is_burst_active(),
        current_octave
    );
}

// -----------------------------------------------------------------------------
// 4. Entry Point
// -----------------------------------------------------------------------------
int main(void) {
    bsp_init();

    synth_init();
    synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);

    oled_ui_show_splash();

    bsp_audio_set_callback(app_audio_callback);

    uint32_t last_ui_ms = bsp_millis();

    while (1) {
        app_poll_inputs();

        uint32_t now = bsp_millis();
        if ((now - last_ui_ms) >= UI_REFRESH_MS) {
            last_ui_ms = now;
            app_ui_refresh();
        }

        bsp_task_poll();
    }

    return 0;
}
