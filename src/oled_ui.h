#ifndef OLED_UI_H
#define OLED_UI_H

#include <stdint.h>
#include <stdbool.h>

void oled_ui_show_splash(void);
void oled_ui_render(
    const bool  active_voices[4],
    const char *note_names[4],
    const float loop_progress[4],
    float grit, float drift, float crush, float noise,
    float cutoff, float fm_ratio, float ring_mod,
    bool  data_burst_active,
    int   current_octave
);

#endif
