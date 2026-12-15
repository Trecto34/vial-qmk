// v4.1 adaptive gaming & input shaping: layer-gated hardware SOCD, frame-accurate combo
// input buffer, and dwell/APM-adaptive tapping term. Pure C, PC-testable; the QMK glue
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

// ---- Frame-accurate combo input buffer (8 slots, ~8 ms pacing, ~90 ms expiry) ----
#define COMBO_SLOTS 8
void ms_combo_push(uint16_t kc, uint32_t now);
// Poll: returns a keycode that should be tapped at `now`, or 0. Emits at most one per
// COMBO_GAP_MS and drops entries older than COMBO_EXPIRE_MS.
uint16_t ms_combo_poll(uint32_t now);
void ms_combo_clear(void);

// ---- Dwell- & APM-adaptive tapping term ----
void ms_dwell_observe(uint32_t dwell_ms);         // feed non-modifier press->release dwell
uint16_t ms_adaptive_tapping_term(uint16_t def);  // def = TAPPING_TERM base (e.g. 185)
uint16_t ms_chordal_tapping_floor(void);          // home-row mod floor when opposite-hand key held (135..145)
uint32_t ms_dwell_ema(void);                     // for MS Stat / tests
