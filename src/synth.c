#include "synth.h"
#ifdef __EMSCRIPTEN__
  #include <math.h>
#else
  /* Minimal freestanding math shim for JieLi pi32v2 (no libm) */
  #ifndef M_PI
    #define M_PI 3.14159265358979323846f
  #endif

  static inline float fabsf(float x) { return x < 0.0f ? -x : x; }

  /* Fast parabolic sine approximation (~0.2% error, plenty for FM/LFO) */
  static inline float sinf(float x) {
      const float two_pi = 6.28318530718f;
      const float pi     = 3.14159265359f;
      /* Wrap x into [-pi, pi] */
      while (x > pi)  x -= two_pi;
      while (x < -pi) x += two_pi;
      float y = 1.27323954f * x - 0.405284735f * x * fabsf(x);
      y = 0.225f * (y * fabsf(y) - y) + y;
      return y;
  }

  static inline float cosf(float x) {
      return sinf(x + 1.57079632679f);
  }

  /* Fast powf(2.0f, x) approximation for MIDI note -> Hz conversion */
  static inline float exp2f_approx(float x) {
      int i = (int)(x >= 0.0f ? x : x - 1.0f);
      float f = x - (float)i;
      float p = 1.0f + f * (0.693147f + f * (0.240226f + f * 0.055504f));
      if (i >= 0) return p * (float)(1u << i);
      return p / (float)(1u << (-i));
  }

  static inline float powf(float base, float exp) {
      if (base == 2.0f) return exp2f_approx(exp);
      return 1.0f;
  }

  static inline float floorf(float x) {
      int i = (int)x;
      return (float)(x < (float)i ? i - 1 : i);
  }
  static inline float tanhf(float x) {
      if (x < -3.0f) return -1.0f;
      if (x >  3.0f) return  1.0f;
      float x2 = x * x;
      return x * (27.0f + x2) / (27.0f + 9.0f * x2);
  }
#endif
#include <stdint.h>
#include <stdbool.h>

#define SAMPLE_RATE 44100.0f
#define MAX_VOICES  4
#define TWO_PI      6.28318530718f

// Hardware Knob Parameters (normalized 0.0 to 1.0)
typedef struct {
    float fm_grit;     // Knob 1: Modulation index (warm bell -> harsh metallic)
    float drift;       // Knob 2: Pitch wobble / tape-speed instability
    float bit_crush;   // Knob 3: Sample-rate reduction & lo-fi grit
    float noise_floor; // Knob 4: CRT hiss + occasional dial-up data bursts
    float cutoff;      // Knob 5: Hallway low-pass filter (0.0 muffled -> 1.0 open)
    float fm_ratio;    // Knob 6: FM modulator ratio (0.0 harmonic -> 1.0 metallic)
    float ring_mod;    // Knob 7: Eerie ring modulator blend (0.0 clean -> 1.0 metallic)
} SynthParams;

// Single Asynchronous Tape-Loop Voice
typedef struct {
    bool    active;
    uint8_t midi_note;    // Stored for clean note-name lookup
    char    note_name[4]; // e.g., "C3", "F#4", "--"
    float   base_freq;    // Target note frequency in Hz
    float   carrier_phase;
    float   mod_phase;
    float   lfo_phase;
    float   lfo_rate;     // Slightly different per voice for organic drift
    float   loop_timer;   // Counts up to loop_length
    float   loop_length;  // Asynchronous duration in seconds
    float   env;          // Smooth fade-in/out envelope (0.0 to 1.0)
} Voice;

// Dial-up / Data-Burst State
typedef struct {
    uint32_t cooldown_samples;
    uint32_t active_samples;
    uint32_t baud_counter;
    uint32_t baud_rate;
    float    phase;
    float    freq;
    bool     is_crackle;
} DataBurst;

static Voice       voices[MAX_VOICES];
static SynthParams params = { 0.35f, 0.25f, 0.15f, 0.25f, 0.85f, 0.15f, 0.0f };
static DataBurst   burst  = { (uint32_t)(SAMPLE_RATE * 4.0f), 0, 0, 147, 0.0f, 1650.0f, false };

// Bit-crusher state
static float    hold_sample   = 0.0f;
static uint32_t crush_counter = 0;

// Fast pseudo-random generator (Xorshift32)
static uint32_t noise_seed = 0xD4500911;
static inline uint32_t fast_rand_u32(void) {
    noise_seed ^= noise_seed << 13;
    noise_seed ^= noise_seed >> 17;
    noise_seed ^= noise_seed << 5;
    return noise_seed;
}

static inline float fast_noise(void) {
    return ((float)(fast_rand_u32() & 0xFFFF) / 32768.0f) - 1.0f;
}

// Helper: Convert MIDI note number to Hz
static float midi_to_freq(uint8_t note) {
    return 440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f);
}

// Helper: Format MIDI note number as short string ("C3", "F#4")
static void format_note_name(uint8_t midi_note, char out[4]) {
    static const char *names[12] = {
        "C", "C#", "D", "D#", "E", "F",
        "F#", "G", "G#", "A", "A#", "B"
    };
    const char *n = names[midi_note % 12];
    int octave = (int)(midi_note / 12) - 1;

    out[0] = n[0];
    if (n[1] != '\0') {
        out[1] = n[1];
        out[2] = '0' + (char)(octave % 10);
        out[3] = '\0';
    } else {
        out[1] = '0' + (char)(octave % 10);
        out[2] = '\0';
    }
}

void synth_init(void) {
    const float default_loops[MAX_VOICES] = { 3.17f, 4.73f, 5.89f, 7.31f };
    const float default_lfos[MAX_VOICES]  = { 0.11f, 0.17f, 0.23f, 0.31f };

    for (int i = 0; i < MAX_VOICES; i++) {
        voices[i].active        = false;
        voices[i].midi_note     = 0;
        voices[i].note_name[0]  = '-';
        voices[i].note_name[1]  = '-';
        voices[i].note_name[2]  = '\0';
        voices[i].base_freq     = 220.0f;
        voices[i].carrier_phase = 0.0f;
        voices[i].mod_phase     = 0.0f;
        voices[i].lfo_phase     = 0.0f;
        voices[i].lfo_rate      = default_lfos[i];
        voices[i].loop_timer    = 0.0f;
        voices[i].loop_length   = default_loops[i];
        voices[i].env           = 0.0f;
    }

    burst.cooldown_samples = (uint32_t)(SAMPLE_RATE * 3.5f);
    burst.active_samples   = 0;
    burst.baud_counter     = 0;
    burst.baud_rate        = 147;
    burst.phase            = 0.0f;
    burst.freq             = 1650.0f;
    burst.is_crackle       = false;
}

void synth_toggle_note(uint8_t midi_note) {
    float freq = midi_to_freq(midi_note);

    for (int i = 0; i < MAX_VOICES; i++) {
        if (voices[i].active && fabsf(voices[i].base_freq - freq) < 0.5f) {
            voices[i].active = false;
            return;
        }
    }

    for (int i = 0; i < MAX_VOICES; i++) {
        if (!voices[i].active) {
            voices[i].active     = true;
            voices[i].midi_note  = midi_note;
            format_note_name(midi_note, voices[i].note_name);
            voices[i].base_freq  = freq;
            voices[i].loop_timer = 0.0f;
            return;
        }
    }
}

void synth_set_params(float grit, float drift, float crush, float noise) {
    params.fm_grit     = grit;
    params.drift       = drift;
    params.bit_crush   = crush;
    params.noise_floor = noise;
}


void synth_set_extra_params(float cutoff, float fm_ratio) {
    params.cutoff   = cutoff;
    params.fm_ratio = fm_ratio;
}
void synth_set_ring_mod(float amount) {
    params.ring_mod = amount;
}


static inline float process_data_burst(float noise_knob) {
    if (noise_knob < 0.05f) return 0.0f;

    if (burst.active_samples > 0) {
        burst.active_samples--;

        if (burst.baud_counter == 0) {
            uint32_t r = fast_rand_u32();
            static const float modem_freqs[5] = { 980.0f, 1200.0f, 1650.0f, 1850.0f, 2200.0f };
            burst.freq = modem_freqs[r % 5];
            burst.is_crackle = ((r >> 8) & 0x03) == 0;
            burst.baud_counter = burst.baud_rate;
        } else {
            burst.baud_counter--;
        }

        float sig;
        if (burst.is_crackle) {
            sig = fast_noise() * 0.9f;
        } else {
            burst.phase += (TWO_PI * burst.freq) / SAMPLE_RATE;
            if (burst.phase >= TWO_PI) burst.phase -= TWO_PI;
            float s = sinf(burst.phase);
            sig = (s > 0.0f ? 0.6f : -0.6f) * 0.4f + s * 0.6f;
        }

        float edge_fade = (burst.active_samples < 400) ? ((float)burst.active_samples / 400.0f) : 1.0f;
        return sig * edge_fade * noise_knob * 0.08f;
    }

    if (burst.cooldown_samples > 0) {
        burst.cooldown_samples--;
    } else {
        uint32_t r = fast_rand_u32();
        burst.active_samples = (uint32_t)(SAMPLE_RATE * (0.08f + ((float)(r & 0xFF) / 255.0f) * 0.37f));
        burst.baud_rate = 73 + ((r >> 8) % 220);
        burst.baud_counter = 0;

        float max_wait = 11.0f - (noise_knob * 6.0f);
        float wait_sec = 2.5f + ((float)((r >> 16) & 0xFF) / 255.0f) * (max_wait - 2.5f);
        burst.cooldown_samples = (uint32_t)(SAMPLE_RATE * wait_sec);
    }

    return 0.0f;
}

// Gentle one-pole low-pass filter state for warm analog "hum"
static float lp_state = 0.0f;
// Fast, lightweight tape-style soft clipper (keeps peaks warm and rounded)
static inline float tape_soft_clip(float x) {
    // Gentle drive (~1.35x) so quiet notes stay clean and loud repeats warm up
    x *= 1.35f;
    if (x > 1.5f)  return 1.0f;
    if (x < -1.5f) return -1.0f;
    return x - (x * x * x) / 6.75f;
}
// Lightweight dreamy tape-delay buffer (~0.37s at 44.1 kHz)
#define DELAY_BUF_SIZE 16384
static float    delay_buf[DELAY_BUF_SIZE];
static uint32_t delay_write_idx = 0;
static float    delay_lp_state  = 0.0f;
static float    warble_phase    = 0.0f;
// Slow LFO for tape wobble
void synth_process(float *out_buffer, uint32_t num_samples) {
    uint32_t crush_step = 1 + (uint32_t)(params.bit_crush * 7.0f);
    float mod_index = 0.6f + (params.fm_grit * 5.5f); // Always has a warm base hum
    float drift_amt = params.drift * 0.025f;
    float fm_ratio  = 0.5f + (params.fm_ratio * 3.5f); // 0.5x warm sub -> 4.0x glassy/metallic

    // Independent hallway low-pass filter (still opens slightly with FM Grit if you want)
    float lp_cutoff = 0.015f + (params.cutoff * params.cutoff) * 0.85f;
    static float ring_phase = 0.0f;
    for (uint32_t s = 0; s < num_samples; s++) {
        float mix = 0.0f;

        for (int i = 0; i < MAX_VOICES; i++) {
            Voice *v = &voices[i];

            float target_env = v->active ? 1.0f : 0.0f;
            v->env += (target_env - v->env) * 0.0005f;
            if (v->env < 0.0001f) continue;

            v->loop_timer += 1.0f / SAMPLE_RATE;
            if (v->loop_timer >= v->loop_length) {
                v->loop_timer -= v->loop_length;
            }

            float loop_pos   = v->loop_timer / v->loop_length;
            float loop_swell = 0.55f + 0.45f * sinf(loop_pos * TWO_PI * 0.5f);

            // Organic pitch drift
            v->lfo_phase += (TWO_PI * v->lfo_rate) / SAMPLE_RATE;
            if (v->lfo_phase >= TWO_PI) v->lfo_phase -= TWO_PI;
            float pitch_mod = 1.0f + sinf(v->lfo_phase) * drift_amt;

            // Main frequency + a slightly detuned twin for thick synth beating
            float freq     = v->base_freq * pitch_mod;
            float mod_freq = freq * fm_ratio; // Encoder 5: sub-octave hum -> glassy metallic
            v->mod_phase += (TWO_PI * mod_freq) / SAMPLE_RATE;
            if (v->mod_phase >= TWO_PI) v->mod_phase -= TWO_PI;

            // Modulator with gentle warmth
            float mod_sig = sinf(v->mod_phase) * mod_index;

            v->carrier_phase += (TWO_PI * freq) / SAMPLE_RATE;
            if (v->carrier_phase >= TWO_PI) v->carrier_phase -= TWO_PI;

            // Core FM tone + soft sub-octave sine hum (half frequency)
            float fm_core = sinf(v->carrier_phase + mod_sig);
            float sub_hum = sinf(v->carrier_phase * 0.5f) * 0.35f;

            // Soft saturation keeps it warm instead of spiky
            float voice_out = tanhf((fm_core + sub_hum) * 1.15f);
            mix += voice_out * v->env * loop_swell * 0.28f;
        }

        // Smooth out the harsh digital edge with the low-pass filter
        lp_state += (mix - lp_state) * lp_cutoff;
        float filtered_mix = lp_state;
            if (params.ring_mod > 0.01f) {
            /* Sweeps from slow 3 Hz ghostly tremolo up to ~180 Hz metallic sidebands */
            float rm_freq = 3.0f + (params.ring_mod * params.ring_mod) * 180.0f;
            ring_phase += (TWO_PI * rm_freq) / SAMPLE_RATE;
            if (ring_phase >= TWO_PI) ring_phase -= TWO_PI;
            float rm_sig = filtered_mix * sinf(ring_phase);
            /* Smoothly blend dry + ring-modulated signal */
            filtered_mix = filtered_mix * (1.0f - params.ring_mod) + rm_sig * params.ring_mod;
        }
// --- Tape Delay with Subtle Warble ---
        // Adjust echo length here (must be less than _SIZE - 100):
        //   8000  = ~0.18s (tight shimmer)
        //   12000 = ~0.27s (warm room echo)
        //   15500 = ~0.35s (long liminal tail)
        float base_delay_samples = 14000.0f;

        // Subtle tape warble LFO (0.35 Hz drift, ±18 samples wobble)
        warble_phase += (TWO_PI * 0.35f) / SAMPLE_RATE;
        if (warble_phase >= TWO_PI) warble_phase -= TWO_PI;
        float wobble_depth = 18.0f + (params.drift * 22.0f); // DRF knob deepens the wobble
        float read_offset  = base_delay_samples + sinf(warble_phase) * wobble_depth;

        // Calculate fractional read position for smooth, click-free warble
        float read_pos = (float)delay_write_idx - read_offset;
        while (read_pos < 0.0f) read_pos += (float)DELAY_BUF_SIZE;

        uint32_t idx0 = (uint32_t)read_pos % DELAY_BUF_SIZE;
        uint32_t idx1 = (idx0 + 1) % DELAY_BUF_SIZE;
        float    frac = read_pos - (float)((uint32_t)read_pos);

        // Linear interpolation between samples keeps the pitch wobble smooth
        float delay_read = delay_buf[idx0] * (1.0f - frac) + delay_buf[idx1] * frac;

        // Darkness control (0.12f = very dark/muffled fog, 0.50f = brighter tape)
        delay_lp_state += (delay_read - delay_lp_state) * 0.22f;

        // Feedback / echo decay length (DRF knob extends the tail)
        float feedback = 0.35f + (params.drift * 0.45f);
        float tape_in  = filtered_mix + (delay_lp_state * feedback);
        delay_buf[delay_write_idx] = tape_soft_clip(tape_in);

        if (++delay_write_idx >= DELAY_BUF_SIZE) {
            delay_write_idx = 0;
        }

        // Blend dry hum with the warbled wet tail
        filtered_mix = (filtered_mix * 0.72f) + (delay_lp_state * 0.38f);

        // Add CRT noise floor + occasional dial-up data bursts AFTER the filter
        filtered_mix += fast_noise() * params.noise_floor * 0.06f;
        filtered_mix += process_data_burst(params.noise_floor);

        // Bit-crush / sample-rate drop
        if (++crush_counter >= crush_step) {
            crush_counter = 0;
            hold_sample = filtered_mix;
        }

        if (hold_sample > 1.0f)  hold_sample = 1.0f;
        if (hold_sample < -1.0f) hold_sample = -1.0f;

        out_buffer[s] = hold_sample;
    }
}

// OLED UI Helper Getters
bool synth_is_voice_active(int voice_idx) {
    if (voice_idx < 0 || voice_idx >= MAX_VOICES) return false;
    return voices[voice_idx].active;
}

const char *synth_get_note_name(int voice_idx) {
    if (voice_idx < 0 || voice_idx >= MAX_VOICES || !voices[voice_idx].active) {
        return "--";
    }
    return voices[voice_idx].note_name;
}

float synth_get_loop_progress(int voice_idx) {
    if (voice_idx < 0 || voice_idx >= MAX_VOICES || voices[voice_idx].loop_length <= 0.0f) {
        return 0.0f;
    }
    return voices[voice_idx].loop_timer / voices[voice_idx].loop_length;
}

bool synth_is_burst_active(void) {
    return burst.active_samples > 0;
}

void synth_clear_all(void) {
    for (int i = 0; i < MAX_VOICES; i++) {
        voices[i].active = false;
        voices[i].env    = 0.0f;
    }
}

int synth_any_voice_active(void) {
    for (int i = 0; i < MAX_VOICES; i++) {
        if (voices[i].active) return 1;
    }
    return 0;
}
