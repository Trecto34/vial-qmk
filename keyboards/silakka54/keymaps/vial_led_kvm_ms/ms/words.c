#include "words.h"

#include <string.h>

#include "rules.h"

static uint16_t word_count, block_count;
static uint8_t block_size;
static const uint8_t *offsets_raw;  // block_count * uint32 LE
static const uint8_t *stream;

static uint32_t block_off(uint16_t b) {
    const uint8_t *p = offsets_raw + (uint32_t)b * 4u;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t words_in(uint16_t b) {
    uint16_t rem = (uint16_t)(word_count - b * block_size);
    return rem < block_size ? (uint8_t)rem : block_size;
}

static int ucmp(const char *a, uint8_t al, const char *b, uint8_t bl) {
    uint8_t n = al < bl ? al : bl;
    int r = memcmp(a, b, n);
    return r ? r : (int)al - (int)bl;
}

bool kb_words_open(const uint8_t *packed) {
    if (!packed || memcmp(packed, "MKW2", 4)) return false;
    word_count = (uint16_t)(packed[4] | (packed[5] << 8));
    block_count = (uint16_t)(packed[6] | (packed[7] << 8));
    block_size = packed[8];
    if (!word_count || !block_count || !block_size) return false;
    offsets_raw = packed + 12;
    stream = offsets_raw + (uint32_t)block_count * 4u;
    return true;
}

bool kb_words_has(const char *word, uint8_t length) {
    if (!block_count || !length || length > KB_MAX_WORD) return false;
    // Binary search for last block whose first word <= word
    uint16_t lo = 0, hi = (uint16_t)(block_count - 1);
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi + 1) >> 1);
        const uint8_t *p = stream + block_off(mid);
        // First word in block always has shared == 0, len == p[1], bytes == p+2
        int c = ucmp((const char *)(p + 2), p[1], word, length);
        if (c <= 0) lo = mid;
        else hi = (uint16_t)(mid - 1);
    }
    const uint8_t *p = stream + block_off(lo);
    uint8_t n = words_in(lo);
    char cur[KB_MAX_WORD + 1];
    uint8_t cur_len = 0;
    for (uint8_t i = 0; i < n; i++) {
        uint8_t shared = *p++;
        uint8_t slen = *p++;
        if (shared + slen <= KB_MAX_WORD) {
            memcpy(cur + shared, p, slen);
            cur_len = (uint8_t)(shared + slen);
        }
        p += slen;
        int c = ucmp(cur, cur_len, word, length);
        if (c == 0) return true;
        if (c > 0) return false;
    }
    return false;
}

static uint16_t lower_bound_byte(uint8_t b0) {
    uint16_t lo = 0, hi = block_count;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        const uint8_t *p = stream + block_off(mid);
        if (p[2] < b0) lo = (uint16_t)(mid + 1);
        else hi = mid;
    }
    return lo;
}

void kb_words_span(uint8_t first, uint16_t *start, uint16_t *end) {
    if (!block_count) { *start = *end = 0; return; }
    uint16_t s = lower_bound_byte(first);
    if (s > 0) s--;  // previous block may end with words starting with `first`
    uint16_t e = lower_bound_byte((uint8_t)(first + 1u));
    *start = s;
    *end = e;
}

void kb_words_accent_span(uint16_t *start, uint16_t *end) {
    if (!block_count) { *start = *end = 0; return; }
    uint16_t s = lower_bound_byte(0x80u);
    if (s > 0) s--;
    *start = s;
    *end = block_count;
}

void kb_words_read_block(uint16_t block, kb_word_fn fn) {
    if (block >= block_count) return;
    const uint8_t *p = stream + block_off(block);
    uint8_t n = words_in(block);
    char cur[KB_MAX_WORD + 1];
    uint8_t cur_len = 0;
    for (uint8_t i = 0; i < n; i++) {
        uint8_t shared = *p++;
        uint8_t slen = *p++;
        if (shared + slen <= KB_MAX_WORD) {
            memcpy(cur + shared, p, slen);
            cur_len = (uint8_t)(shared + slen);
            fn(cur, cur_len);
        }
        p += slen;
    }
}
