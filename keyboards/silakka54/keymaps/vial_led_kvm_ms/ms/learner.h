// v4.1 Gboard-style adaptive learner: edit-intent classifier, online motor adaptation,
// personal language caches and adaptive confidence threshold. Pure C (runs in firmware
// and in PC tests); word validity is provided via weak hooks.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define MS_LEARN_MAX_WORD 16

// ---- Weak hooks the host environment must provide ----
bool ms_learn_word_is_valid(const char *w, uint8_t len);  // Tier-1/Tier-2 validity (active language)

// ---- Events (fed by the engine) ----
void ms_learn_reset(void);
void ms_learn_char(uint8_t c, uint32_t now);              // user typed a char (retype capture + timing)
void ms_learn_delete(uint8_t c, uint32_t now);            // user backspaced this char
void ms_learn_word_boundary(uint32_t now,                  // trigger char ended a word: classify D->R
                            const char *cur_word, uint8_t clen,
                            const char *prev_word, uint8_t plen);
void ms_learn_enter(void);                                 // Enter: flush pending classification as mind-change-safe
void ms_learn_flush_pending(void);                          // drop pending D->R capture without learning (mind change)
void ms_learn_on_fix(const char *raw, uint8_t rlen,        // autocorrect applied raw -> fixed (accepted, so far)
                     const char *fixed, uint8_t flen,
                     const char *prev, uint8_t plen, uint32_t now);
void ms_learn_on_undo(const char *raw, uint8_t rlen);      // user 1-tap-undid a fix: penalize it

// ---- Scores (added to candidate log-probs by the engine) ----
float ms_learn_word_bonus(const char *w, uint8_t len);     // dynamic user dictionary (LRU + freq decay)
float ms_learn_bigram_bonus(const char *prev, uint8_t pl, const char *cur, uint8_t cl);
float ms_learn_motor_bonus(const char *typed, uint8_t tl, const char *cand, uint8_t cl, uint32_t flight_ms);

// Adaptive fix threshold: base (e.g. KB_FIX_AT) adjusted by the rolling 50-fix undo rate.
float ms_learn_fix_threshold(float base);
float ms_learn_undo_rate(void);  // 0..1, for MS Stat / tests
uint32_t ms_learn_flight_ms(void);  // last inter-key flight time (motor gate)

// ---- Persistence (compact packed records for the Flash ring; glue does the I/O) ----
#define MS_LEARN_REC_MAX 240
void ms_learn_snapshot(uint8_t *buf, uint16_t *len);      // full packed state (boot fallback / tests)
void ms_learn_restore(const uint8_t *buf, uint16_t len);   // replay packed records (delta pages use the same format)
void ms_learn_set_socd(uint8_t mode);
uint8_t ms_learn_socd(void);
