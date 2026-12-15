// Front-coded MKW3 (frequency-ranked) / MKW2 word list reader + MKBG sorted Flash bigram lookup (0 B RAM).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef void (*kb_word_fn)(const char *word, uint8_t length, uint8_t rank);

typedef struct {
    uint16_t word_count, block_count;
    uint8_t block_size;
    bool has_rank;  // true for MKW3, false for legacy MKW2
    const uint8_t *offsets_raw;
    const uint8_t *stream;
} kb_dict_t;

// Stateless dictionary helpers (used by auto language detector on both EN & PT Flash dicts simultaneously).
bool kb_dict_open(kb_dict_t *d, const uint8_t *packed);
uint8_t kb_dict_rank(const kb_dict_t *d, const char *word, uint8_t length);  // 0 if absent, 1..255 if present
bool kb_dict_has(const kb_dict_t *d, const char *word, uint8_t length);
bool kb_dict_has_unaccented(const kb_dict_t *d, const char *word, uint8_t length);
bool kb_dict_has_edit1(const kb_dict_t *d, const char *word, uint8_t length);
bool kb_words_find_edit1(const char *word, uint8_t length, char *out, uint8_t *out_len);

typedef struct {
    const uint8_t *bits;
    uint32_t nbits;
    uint8_t k;
} kb_bloom_t;

bool kb_bloom_open(kb_bloom_t *b, const uint8_t *packed);
bool kb_bloom_has(const kb_bloom_t *b, const char *word, uint8_t length);

// Active global dictionary + Tier-2 validity Bloom filter + Flash bigram table used by keyboard.c fixer.
bool kb_words_open(const uint8_t *packed);
bool kb_words_set_bloom(const uint8_t *packed_bloom);
bool kb_words_bloom_has(const char *word, uint8_t length);
uint8_t kb_words_rank(const char *word, uint8_t length);
bool kb_words_has(const char *word, uint8_t length);
void kb_words_span(uint8_t first, uint16_t *start, uint16_t *end);
void kb_words_accent_span(uint16_t *start, uint16_t *end);
void kb_words_read_block(uint16_t block, kb_word_fn fn);

bool kb_bigrams_open(const uint8_t *packed);
uint8_t kb_bigram_score(const char *prev, uint8_t plen, const char *cur, uint8_t clen);
