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
void fm1_alnk0_irq(void) {}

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
 * Fault Handler (required by fm1_irq.h) — red screen + reboot on crash
 * -------------------------------------------------------------------------- */
static void fm1_fault(const fm1_crash_t *c) {
    (void)c;
    fm1_lcd_backlight(1);
    fm1_lcd_fill_rect(0, 0, FM1_LCD_WIDTH, FM1_LCD_HEIGHT, COLOR_RED);
    fm1_delay_ms(1500);
    fm1_reboot();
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
    fm1_adc_init();

    synth_init();
    synth_set_params(knob_grit, knob_drift, knob_crush, knob_noise);

    oled_ui_show_splash();

    /* Temporarily skip audio DMA IRQ to verify UI + controls run stably */
    /* int rc = fm1_audio_init(dma_buf, AUDIO_HALF_WORDS, audio_isr, 3); */
    /* (void)rc; */

    fm1_irq_enable_all();

    /* CHECKPOINT 5: CYAN = boot & IRQs OK */
    fm1_lcd_fill_rect(0, 160, 240, 40, 0x07FFu);
    fm1_delay_ms(500);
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
        int32_t d1
