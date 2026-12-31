#ifndef SYNTH_H
#define SYNTH_H

#include <stdint.h>
#include <stdbool.h>

void synth_init(void);
void synth_toggle_note(uint8_t midi_note);
void synth_set_params(float grit, float drift, float crush, float noise);
void synth_set_extra_params(float cutoff, float wow);
void synth_clear_all(void);
int  synth_any_voice_active(void);
int  synth_any_voice_active(void);
bool  synth_is_burst_active(void);
void synth_process(float *out_buffer, uint32_t num_samples);

// OLED UI helper getters
bool        synth_is_voice_active(int voice_idx);
const char *synth_get_note_name(int voice_idx);
float       synth_get_loop_progress(int voice_idx);
bool        synth_is_burst_active(void);

#endif
