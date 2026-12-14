// Front-coded MKW2 word list reader (zero Huffman RAM, supports EN ASCII + PT-BR 0x80..0x8B accents).
#pragma once
#include <stdbool.h>
#include <stdint.h>

typedef void (*kb_word_fn)(const char *word, uint8_t length);

bool kb_words_open(const uint8_t *packed);
bool kb_words_has(const char *word, uint8_t length);
void kb_words_span(uint8_t first, uint16_t *start, uint16_t *end);
void kb_words_accent_span(uint16_t *start, uint16_t *end);
void kb_words_read_block(uint16_t block, kb_word_fn fn);
