// v4 Unified Bilingual Word+3-gram Flash Embedding + Self-Normalized 96-dim SRAM GRU (~1.1 ms/word on RP2040 @ 240 MHz).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define V4_EMBED 24
#define V4_HIDDEN 96

#define V4_TOK_PAD       0u
#define V4_TOK_BOS       1u
#define V4_TOK_PERIOD    2u
#define V4_TOK_QMARK     3u
#define V4_TOK_EXCL      4u
#define V4_TOK_COMMA     5u
#define V4_TOK_POR_QUE   6u
#define V4_TOK_POR_QUE_C 7u
#define V4_TOK_UNK       8u

typedef struct {
    int16_t h[V4_HIDDEN];  // Q14 fixed-point hidden state in [-16384, +16384] == [-1.0, +1.0]
} gru_state_t;

typedef struct {
    float proj[V4_EMBED];  // W_p @ h + b_p
    float logz;            // calibrated scalar logZ(h) head prediction
} gru_pred_t;

bool gru_v4_open(const uint8_t *packed);
bool gru_v4_ready(void);

// Initialize state to h_0 = GRU(0, <bos>) (ready to score the first word of a sentence).
void gru_v4_reset_bos(gru_state_t *st);

// Compute output projection + calibrated logZ(h) from a GRU state (~0.07 ms).
void gru_v4_predict(const gru_state_t *st, gru_pred_t *pred);

// Score a candidate word (internal 1-byte PT encoding; may be "por que", "por qu\x85", ".", "?", "!", ",").
// Returns calibrated self-normalized log P(word | st) = dot(proj, emb(word)) + bias(word) - logZ(st).
// For OOV long-tail words, `mkw3_rank` (0..255) provides the unigram prior bias.
float gru_v4_score(const gru_pred_t *pred, const char *word, uint8_t len, uint8_t mkw3_rank);

// Advance GRU state by one word (or punctuation token): out = GRU(in, emb(word)) (~1.1 ms @ 240 MHz).
void gru_v4_step(const gru_state_t *in, const char *word, uint8_t len, gru_state_t *out);

// Advance GRU state by a fixed special token ID (e.g. V4_TOK_BOS, V4_TOK_PERIOD, V4_TOK_QMARK).
void gru_v4_step_id(const gru_state_t *in, uint16_t tok_id, gru_state_t *out);
float gru_v4_score_id(const gru_pred_t *pred, uint16_t tok_id);
