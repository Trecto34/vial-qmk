// v4.1 adaptive gaming & input shaping: gaming-gated hardware SOCD, the Fn+G AI-bypass
// chord, and dwell/APM-adaptive tapping term. Pure C, PC-testable; the QMK glue
// in ms_qmk.c performs the actual register/unregister/tap calls.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// ---- Layer-gated SOCD (Simultaneous Opposing Cardinal Directions) ----
typedef enum { SOCD_OFF = 0, SOCD_NEUTRAL = 1, SOCD_LAST_WIN = 2 } socd_mode_t;

// Indices: 0=A, 1=D, 2=W, 3=S. Pairs: (0,1) horizontal, (2,3) vertical.
#define SOCD_KEYS 4
typedef struct {
    bool held[SOCD_KEYS];       // physical state
    uint8_t last_dir[2];        // pair winner for LAST_WIN (index or 0xFF)
    uint8_t logical;            // desired logical (registered) mask
} socd_state_t;

// Feed a physical press/release; returns the new logical mask. The glue registers bits
// that appeared and unregisters bits that disappeared.
uint8_t ms_socd_event(socd_state_t *s, socd_mode_t mode, uint8_t idx, bool pressed);
const char *ms_socd_mode_name(socd_mode_t m);

// ---- MO(1)+G AI-bypass chord ----
typedef enum {
    MS_AI_COMBO_PASS = 0,
    MS_AI_COMBO_SWALLOW,
    MS_AI_COMBO_TOGGLE
} ms_ai_combo_result_t;

typedef struct {
    bool fn_held;
    bool g_active;
} ms_ai_combo_state_t;

// Track Fn and G independently so Fn may be released before G. TOGGLE means
// swallow the G press and toggle the AI bypass; SWALLOW means swallow its release.
ms_ai_combo_result_t ms_ai_combo_event(ms_ai_combo_state_t *s, bool is_fn, bool is_g, bool pressed);

// ---- Dwell- & APM-adaptive tapping term ----
void ms_dwell_observe(uint32_t dwell_ms);         // feed non-modifier press->release dwell
uint16_t ms_adaptive_tapping_term(uint16_t def);  // def = TAPPING_TERM base (e.g. 185)
uint16_t ms_chordal_tapping_floor(void);          // home-row mod floor when opposite-hand key held (135..145)
uint32_t ms_dwell_ema(void);                     // for MS Stat / tests
