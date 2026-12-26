// The choice of the accent key: which accent comes next. No QMK code here, so accent_test.c runs on the PC.
#pragma once
#include <stdbool.h>
#include <string.h>
#include "accent_first.h"
#include "symbols.h"

typedef struct {
    uint8_t order[5]; // the accents of the last letter, then the letter without an accent
    uint8_t n, i;     // n = 0: no cycle
} ms_accent_t;

// `near` holds the n characters before the cursor. Returns the character that replaces the last one, or 0.
static inline uint8_t ms_accent_next(const uint8_t *near, uint8_t n, ms_accent_t *a) {
    static const uint8_t ACCENTS[6][5] = { // for a e o i u c; the order of a, e, o is also in accent_first.h
        {MS_CH_A_TILDE, MS_CH_A_ACUTE, MS_CH_A_CIRC, MS_CH_A_GRAVE}, {MS_CH_E_ACUTE, MS_CH_E_CIRC},
        {MS_CH_O_ACUTE, MS_CH_O_TILDE, MS_CH_O_CIRC}, {MS_CH_I_ACUTE}, {MS_CH_U_ACUTE}, {MS_CH_C_CED},
    };
    if (!n) return 0;
    uint8_t last = near[n - 1], base = ms_strip_accent(last);
    const char *at = base ? strchr("aeoiuc", base) : NULL;
    if (!at) return 0;
    uint8_t v = (uint8_t)(at - "aeoiuc");
    if (!a->n) {
        const uint8_t *list = ACCENTS[v];
        uint8_t len = 0, first = 0, idx[2] = {0, 0};
        while (len < 5 && list[len]) len++;
        for (uint8_t i = 0; v < 3 && i < 2 && n >= i + 2; i++) {
            uint8_t c = near[n - 2 - i], b = ms_strip_accent(c);
            if (b < 'a' || b > 'z') break;
            idx[i] = ms_tolower(c) == MS_CH_C_CED ? 27 : (uint8_t)(b - 'a' + 1);
        }
        if (v < 3) first = (uint8_t)(ACCENT_FIRST[v][idx[0]][idx[1]] - '0');
        // "está" is more usual than words such as "questão", but the two letters before the vowel are the same.
        bool est = n >= 4 && ms_tolower(near[n - 4]) == 'e' && ms_tolower(near[n - 3]) == 's' && ms_tolower(near[n - 2]) == 't';
        uint8_t before = n >= 5 ? ms_strip_accent(near[n - 5]) : 0;
        if (v == 0 && est && (before < 'a' || before > 'z')) first = 1;
        a->order[a->n++] = list[first];
        for (uint8_t i = 0; i < len; i++)
            if (i != first) a->order[a->n++] = list[i];
        a->order[a->n++] = base;
        a->i = 0;
        for (uint8_t i = 0; i < a->n; i++) // the letter can have an accent already
            if (ms_tolower(last) != base && a->order[i] == ms_tolower(last)) a->i = (uint8_t)((i + 1) % a->n);
    }
    uint8_t c = a->order[a->i];
    a->i = (uint8_t)((a->i + 1) % a->n);
    if (last != ms_tolower(last)) c = ms_is_accent_lower(c) ? (uint8_t)(c + MS_CH_UPPER_BIT) : (uint8_t)(c - 'a' + 'A');
    return c;
}
