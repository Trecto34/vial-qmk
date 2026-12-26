// Run on the PC: cc -Wall -I. accent_test.c -o /tmp/accent_test && /tmp/accent_test
#include <assert.h>
#include <stdio.h>
#include "accent.h"

// Types `word`; each * is one tap of the accent key. The result must be the characters `want`.
static void is(const char *word, const uint8_t *want) {
    uint8_t t[32] = {0}, n = 0;
    ms_accent_t a = {0};
    for (const char *p = word; *p; p++) {
        if (*p != '*') { t[n++] = (uint8_t)*p; a.n = 0; continue; }
        uint8_t c = ms_accent_next(t, n, &a);
        if (c) t[n - 1] = c;
    }
    if (strcmp((char *)t, (const char *)want)) { printf("wrong: %s\n", word); assert(0); }
}
#define IS(word, ...) is(word, (const uint8_t[]){__VA_ARGS__, 0})

int main(void) {
    const uint8_t A = MS_CH_A_TILDE, C = MS_CH_C_CED, UP = MS_CH_UPPER_BIT;
    IS("na*o", 'n', A, 'o');
    IS("voce*", 'v', 'o', 'c', MS_CH_E_CIRC);
    IS("esta*", 'e', 's', 't', MS_CH_A_ACUTE);
    IS("questa*", 'q', 'u', 'e', 's', 't', A);
    IS("a esta*", 'a', ' ', 'e', 's', 't', MS_CH_A_ACUTE);
    IS("ac*a*o", 'a', C, A, 'o');
    IS("ac*o*es", 'a', C, MS_CH_O_TILDE, 'e', 's');
    IS("C*", (uint8_t)(C + UP));
    IS("NA*O", 'N', (uint8_t)(A + UP), 'O');
    IS("e*", MS_CH_E_ACUTE);
    IS("e**", MS_CH_E_CIRC);
    IS("e***", 'e');
    IS("e****", MS_CH_E_ACUTE);
    IS("i**", 'i');
    IS("x*", 'x');
    IS("a *", 'a', ' ');
    ms_accent_t a = {0};
    assert(!ms_accent_next((const uint8_t *)"", 0, &a));
    uint8_t seen = MS_CH_E_ACUTE; // an accent that is there already: the first tap goes on from it
    assert(ms_accent_next(&seen, 1, &a) == MS_CH_E_CIRC);
    puts("accent key: all checks passed");
    return 0;
}
