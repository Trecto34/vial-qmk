// Automatic EN <-> PT-BR language detector using both Flash MKW2 wordlists + accent/stopword cues.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "keyboard.h"

bool lang_auto_init(const uint8_t *packed_en_words, const uint8_t *packed_pt_words);
void lang_auto_set_blooms(const uint8_t *packed_en_bloom, const uint8_t *packed_pt_bloom);
void lang_auto_reset(void);
void lang_auto_backspace(void);
kb_lang_t lang_auto_on_char(char c, uint32_t now, kb_lang_t cur_lang);
bool lang_auto_other_dict_has(const char *w, uint8_t len, kb_lang_t active_lang);
bool lang_auto_other_tier1_has(const char *w, uint8_t len, kb_lang_t active_lang);
