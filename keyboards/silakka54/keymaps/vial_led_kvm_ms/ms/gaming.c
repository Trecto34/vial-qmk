// v4.1 gaming module. See gaming.h.
#include "gaming.h"

#include <string.h>

// ---------------------------------------------------------------------------
// SOCD
// ---------------------------------------------------------------------------
static const uint8_t OPP[SOCD_KEYS] = {1, 0, 3, 2};
static const uint8_t PAIR[SOCD_KEYS] = {0, 0, 1, 1};

uint8_t ms_socd_event(socd_state_t *s, socd_mode_t mode, uint8_t idx, bool pressed) {
    if (idx >= SOCD_KEYS) return s->logical;
    if (pressed) {
        s->held[idx] = true;
        s->last_dir[PAIR[idx]] = idx;  // newest input wins the pair bookkeeping
    } else {
        s->held[idx] = false;
        if (s->last_dir[PAIR[idx]] == idx) s->last_dir[PAIR[idx]] = OPP[idx];
    }

    uint8_t mask = 0;
    if (mode == SOCD_OFF) {
        for (uint8_t i = 0; i < SOCD_KEYS; i++) if (s->held[i]) mask |= (uint8_t)(1u << i);
    } else {
        for (uint8_t p = 0; p < 2; p++) {
            uint8_t a = (uint8_t)(p * 2), b = (uint8_t)(p * 2 + 1);
            bool ha = s->held[a], hb = s->held[b];
            if (ha && hb) {
                if (mode == SOCD_NEUTRAL) {
                    // A + D = neither (CS2 anti-cheat safe)
                } else {  // SOCD_LAST_WIN
                    mask |= (uint8_t)(1u << (s->last_dir[p] & 7));
                }
            } else if (ha) mask |= (uint8_t)(1u << a);
            else if (hb) mask |= (uint8_t)(1u << b);
        }
    }
    s->logical = mask;
    return mask;
}

const char *ms_socd_mode_name(socd_mode_t m) {
    return m == SOCD_OFF ? "off" : m == SOCD_NEUTRAL ? "neutral" : "last-win";
}

// ---------------------------------------------------------------------------
// MO(1)+G AI-bypass chord
// ---------------------------------------------------------------------------
ms_ai_combo_result_t ms_ai_combo_event(ms_ai_combo_state_t *s, bool is_fn, bool is_g, bool pressed) {
    if (is_fn) {
        s->fn_held = pressed;
        return MS_AI_COMBO_PASS;
    }
    if (!is_g) return MS_AI_COMBO_PASS;

    if (pressed) {
        s->g_active = s->fn_held;
        return s->g_active ? MS_AI_COMBO_TOGGLE : MS_AI_COMBO_PASS;
    }
    if (!s->g_active) return MS_AI_COMBO_PASS;

    s->g_active = false;
    return MS_AI_COMBO_SWALLOW;
}

// ---------------------------------------------------------------------------
// Dwell- & APM-adaptive tapping term
// ---------------------------------------------------------------------------
#define DWELL_EMA_N 16
static uint32_t dwell_ema_ms = 0;
static uint8_t dwell_n = 0;

void ms_dwell_observe(uint32_t dwell_ms) {
    if (dwell_ms > 1000) return;  // ignore absurd (held/AFK) samples
    if (dwell_n < DWELL_EMA_N) {
        dwell_ema_ms = (dwell_ema_ms * dwell_n + dwell_ms) / (dwell_n + 1);
        dwell_n++;
    } else {
        dwell_ema_ms = (dwell_ema_ms * 15 + dwell_ms) / 16;  // EMA
    }
}

uint32_t ms_dwell_ema(void) { return dwell_n ? dwell_ema_ms : 0; }

// Map: slow typists (~250 ms dwell) keep the base; fast bursts (~90 ms) drop to the floor.
uint16_t ms_adaptive_tapping_term(uint16_t def) {
    if (!dwell_n) return def;
    uint32_t ema = dwell_ema_ms;
    uint16_t lo = 125, hi = def;
    if (hi <= lo) return def;
    if (ema >= 180) return def;          // slow/relaxed typing: full term
    if (ema <= 70) return lo;            // fast bursts: floor
    // linear 70..180 ms dwell -> lo..hi (~185 ms base drops toward 125 ms in fast bursts)
    uint32_t t = lo + ((ema - 70u) * (uint32_t)(hi - lo)) / 110u;
    return (uint16_t)t;
}

// Home-row mod floor: opposite-hand guard active -> never below 135..145 ms so mod-taps
// stay reliable even in fast bursts. Slightly above the generic floor for key stability.
uint16_t ms_chordal_tapping_floor(void) { return 140; }
