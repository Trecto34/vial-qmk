// v4 On-Keyboard Autocorrect Engine: <2ms MKW3/MKBF fast-path + unified bilingual 24d Zipf/3-gram SRAM GRU
// + 5-word pipelined deferred Viterbi lattice + minimal-diff HID replay + 1-tap Backspace undo + self-learning.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "rules.h"

#define KB_MAX_TEXT 48  // supports multi-word minimal-diff phrase fixes up to 47 chars

typedef enum { KB_PASS, KB_SWALLOW } kb_verdict_t;

typedef enum {
    KB_OUT_TEXT,
    KB_OUT_BACKSPACE,
} kb_out_kind_t;

typedef struct {
    kb_out_kind_t kind;
    uint8_t count;
    char text[KB_MAX_TEXT + 1];
    char orig[KB_MAX_TEXT + 1];  // original screen text replaced (for 1-tap Backspace undo + ignore)
} kb_out_t;

typedef enum { KB_LANG_EN = 0, KB_LANG_PT = 1 } kb_lang_t;
typedef enum { KB_OFF, KB_FIX_ONLY } kb_mode_t;

bool kb_open_v4(const uint8_t *v4_model, const uint8_t *words, const uint8_t *bigrams, const uint8_t *bloom, kb_lang_t lang);
// Instant 0.001ms dictionary swap while preserving unified bilingual GRU state & Viterbi lattice!
bool kb_swap_lang_v4(const uint8_t *words, const uint8_t *bigrams, const uint8_t *bloom, kb_lang_t lang);

// Where a letter is: hand 0 left, 1 right, 2 thumb; column 0 = leftmost of that half; row 0 = top.
void kb_set_key_pos(uint8_t letter, uint8_t hand, uint8_t col, uint8_t row);
bool kb_opposite_hands(uint8_t a, uint8_t b);  // two letters a-z
kb_lang_t kb_lang(void);
void kb_set_mode(kb_mode_t mode);
kb_mode_t kb_mode(void);
bool kb_enabled(void);
bool kb_fixing(void);

kb_verdict_t kb_key_char(char c, uint32_t now);
kb_verdict_t kb_key_backspace(uint32_t now);
kb_verdict_t kb_key_enter(uint32_t now);
kb_verdict_t kb_key_other(uint32_t now);

void kb_new_line(void);
void kb_freeze(bool on);   // game/host bypass: no fixes, inference, language detection or learner updates
bool kb_frozen(void);
void kb_undo_last_fix(const char *orig_text, uint8_t fixed_len);
void kb_work(uint32_t now);
bool kb_output(kb_out_t *out);
