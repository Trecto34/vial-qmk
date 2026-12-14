// Front-coded MKW2 word list reader (zero Huffman RAM, supports EN ASCII + PT-BR 0x80..0x8B accents).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef void (*kb_word_fn)(const char *word, uint8_t length);

typedef struct {
    uint16_t word_count, block_count;
    uint8_t block_size;
    const uint8_t *offsets_raw;
    const uint8_t *stream;
} kb_dict_t;

// Stateless dictionary helpers (used by auto language detector on both EN & PT Flash dicts simultaneously).
bool kb_dict_open(kb_dict_t *d, const uint8_t *packed);
bool kb_dict_has(const kb_dict_t *d, const char *word, uint8_t length);
bool kb_dict_has_unaccented(const kb_dict_t *d, const char *word, uint8_t length);
bool kb_dict_has_edit1(const kb_dict_t *d, const char *word, uint8_t length);

// Active global dictionary used by keyboard.c fixer.
bool kb_words_open(const uint8_t *packed);
bool kb_words_has(const char *word, uint8_t length);
void kb_words_span(uint8_t first, uint16_t *start, uint16_t *end);
void kb_words_accent_span(uint16_t *start, uint16_t *end);
void kb_words_read_block(uint16_t block, kb_word_fn fn);
