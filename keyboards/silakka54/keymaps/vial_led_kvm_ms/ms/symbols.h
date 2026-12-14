// 55-symbol unified EN (43) + PT-BR (55) vocabulary and internal 1-byte PT accent codes.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define KB_SYMBOLS 55
#define KB_CONTEXT 64
#define KB_BOS 1
#define KB_EOS 2
#define KB_COMPLETE 3
#define KB_FIX 4
#define KB_GUARD 5
#define KB_NOTHING 6
#define KB_HOLD 7
#define KB_UNK 8
#define KB_ZERO 16          // every digit
#define KB_FIRST_LETTER 17  // a to z follow in order (17..42)
#define KB_FIRST_ACCENT 43  // á à â ã é ê í ó ô õ ú ç follow in order (43..54)

// Internal 1-byte encoding for the 12 Brazilian Portuguese accented letters:
// Lowercase: 0x80..0x8B, Uppercase: 0x90..0x9B (1 byte == 1 screen character == 1 Backspace!)
#define MS_CH_A_ACUTE 0x80u  // á
#define MS_CH_A_GRAVE 0x81u  // à
#define MS_CH_A_CIRC  0x82u  // â
#define MS_CH_A_TILDE 0x83u  // ã
#define MS_CH_E_ACUTE 0x84u  // é
#define MS_CH_E_CIRC  0x85u  // ê
#define MS_CH_I_ACUTE 0x86u  // í
#define MS_CH_O_ACUTE 0x87u  // ó
#define MS_CH_O_CIRC  0x88u  // ô
#define MS_CH_O_TILDE 0x89u  // õ
#define MS_CH_U_ACUTE 0x8Au  // ú
#define MS_CH_C_CED   0x8Bu  // ç

#define MS_CH_UPPER_BIT 0x10u  // 0x90..0x9B = Á À Â Ã É Ê Í Ó Ô Õ Ú Ç

// The symbol of each printable ASCII character, from ' ' (32) to '~' (126).
static const uint8_t KB_SYMBOL_OF[95] = {
    9, 14, 8, 8, 8, 8, 8, 10, 8, 8, 8, 8, 12, 15, 11, 8,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 8, 8, 8, 8, 8, 13,
    8, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 8, 8, 8, 8, 8,
    8, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
    32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 8, 8, 8, 8,
};

static inline bool ms_is_accent_lower(uint8_t c) { return c >= 0x80u && c <= 0x8Bu; }
static inline bool ms_is_accent_upper(uint8_t c) { return c >= 0x90u && c <= 0x9Bu; }

static inline bool ms_is_letter(uint8_t c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || ms_is_accent_lower(c) || ms_is_accent_upper(c);
}

static inline bool ms_is_upper(uint8_t c) {
    return (c >= 'A' && c <= 'Z') || ms_is_accent_upper(c);
}

static inline uint8_t ms_tolower(uint8_t c) {
    if (c >= 'A' && c <= 'Z') return (uint8_t)(c - 'A' + 'a');
    if (ms_is_accent_upper(c)) return (uint8_t)(c - MS_CH_UPPER_BIT);
    return c;
}

static inline uint8_t ms_toupper(uint8_t c) {
    if (c >= 'a' && c <= 'z') return (uint8_t)(c - 'a' + 'A');
    if (ms_is_accent_lower(c)) return (uint8_t)(c + MS_CH_UPPER_BIT);
    return c;
}

static inline uint8_t ms_strip_accent(uint8_t c) {
    static const uint8_t STRIP[12] = {'a', 'a', 'a', 'a', 'e', 'e', 'i', 'o', 'o', 'o', 'u', 'c'};
    c = ms_tolower(c);
    if (ms_is_accent_lower(c)) return STRIP[c - 0x80u];
    return c;
}

static inline uint8_t ms_symbol_of(uint8_t c) {
    if (c >= 32u && c <= 126u) return KB_SYMBOL_OF[c - 32u];
    if (ms_is_accent_lower(c)) return (uint8_t)(KB_FIRST_ACCENT + (c - 0x80u));
    if (ms_is_accent_upper(c)) return (uint8_t)(KB_FIRST_ACCENT + (c - 0x90u));
    return KB_UNK;
}
