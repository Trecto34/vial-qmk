#include "words.h"

#include <string.h>

#include "rules.h"
#include "symbols.h"

static kb_dict_t active_dict;

static uint32_t dict_block_off(const kb_dict_t *d, uint16_t b) {
    const uint8_t *p = d->offsets_raw + (uint32_t)b * 4u;
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t dict_words_in(const kb_dict_t *d, uint16_t b) {
    uint16_t rem = (uint16_t)(d->word_count - b * d->block_size);
    return rem < d->block_size ? (uint8_t)rem : d->block_size;
}

static int ucmp(const char *a, uint8_t al, const char *b, uint8_t bl) {
    uint8_t n = al < bl ? al : bl;
    int r = memcmp(a, b, n);
    return r ? r : (int)al - (int)bl;
}

bool kb_dict_open(kb_dict_t *d, const uint8_t *packed) {
    if (!d || !packed || memcmp(packed, "MKW2", 4)) return false;
    d->word_count = (uint16_t)(packed[4] | (packed[5] << 8));
    d->block_count = (uint16_t)(packed[6] | (packed[7] << 8));
    d->block_size = packed[8];
    if (!d->word_count || !d->block_count || !d->block_size) return false;
    d->offsets_raw = packed + 12;
    d->stream = d->offsets_raw + (uint32_t)d->block_count * 4u;
    return true;
}

bool kb_dict_has(const kb_dict_t *d, const char *word, uint8_t length) {
    if (!d || !d->block_count || !length || length > KB_MAX_WORD) return false;
    uint16_t lo = 0, hi = (uint16_t)(d->block_count - 1);
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi + 1) >> 1);
        const uint8_t *p = d->stream + dict_block_off(d, mid);
        int c = ucmp((const char *)(p + 2), p[1], word, length);
        if (c <= 0) lo = mid;
        else hi = (uint16_t)(mid - 1);
    }
    const uint8_t *p = d->stream + dict_block_off(d, lo);
    uint8_t n = dict_words_in(d, lo);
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

static uint16_t dict_lower_bound_byte(const kb_dict_t *d, uint8_t b0) {
    uint16_t lo = 0, hi = d->block_count;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        const uint8_t *p = d->stream + dict_block_off(d, mid);
        if (p[2] < b0) lo = (uint16_t)(mid + 1);
        else hi = mid;
    }
    return lo;
}

static void dict_span(const kb_dict_t *d, uint8_t first, uint16_t *start, uint16_t *end) {
    if (!d->block_count) { *start = *end = 0; return; }
    uint16_t s = dict_lower_bound_byte(d, first);
    if (s > 0) s--;
    uint16_t e = dict_lower_bound_byte(d, (uint8_t)(first + 1u));
    *start = s;
    *end = e;
}

static void dict_accent_span(const kb_dict_t *d, uint16_t *start, uint16_t *end) {
    if (!d->block_count) { *start = *end = 0; return; }
    uint16_t s = dict_lower_bound_byte(d, 0x80u);
    if (s > 0) s--;
    *start = s;
    *end = d->block_count;
}

static bool match_unaccented(const char *a, uint8_t al, const char *b, uint8_t bl) {
    if (al != bl) return false;
    for (uint8_t i = 0; i < al; i++) {
        if (ms_strip_accent((uint8_t)a[i]) != ms_strip_accent((uint8_t)b[i])) return false;
    }
    return true;
}

static bool is_edit1_unaccented(const char *a, uint8_t al, const char *b, uint8_t bl) {
    int diff = (int)al - (int)bl;
    if (diff < -1 || diff > 1) return false;
    if (al == bl) {
        uint8_t m = 0;
        uint8_t pos[2] = {0, 0};
        for (uint8_t i = 0; i < al; i++) {
            if (ms_strip_accent((uint8_t)a[i]) != ms_strip_accent((uint8_t)b[i])) {
                if (m == 2) return false;
                pos[m++] = i;
            }
        }
        if (m == 1) return true;
        if (m == 2 && pos[1] == pos[0] + 1) {
            return ms_strip_accent((uint8_t)a[pos[0]]) == ms_strip_accent((uint8_t)b[pos[1]]) &&
                   ms_strip_accent((uint8_t)a[pos[1]]) == ms_strip_accent((uint8_t)b[pos[0]]);
        }
        return false;
    }
    const char *sh = (al < bl) ? a : b;
    const char *lg = (al < bl) ? b : a;
    uint8_t sl = (al < bl) ? al : bl;
    uint8_t i = 0, j = 0;
    bool skipped = false;
    while (i < sl && j < sl + 1) {
        if (ms_strip_accent((uint8_t)sh[i]) == ms_strip_accent((uint8_t)lg[j])) {
            i++;
            j++;
        } else if (!skipped) {
            skipped = true;
            j++;
        } else {
            return false;
        }
    }
    return true;
}

static bool scan_span_pred(const kb_dict_t *d, uint16_t start, uint16_t end,
                           const char *word, uint8_t length, bool edit1) {
    char cur[KB_MAX_WORD + 1];
    uint8_t cur_len = 0;
    for (uint16_t blk = start; blk < end; blk++) {
        const uint8_t *p = d->stream + dict_block_off(d, blk);
        uint8_t n = dict_words_in(d, blk);
        for (uint8_t i = 0; i < n; i++) {
            uint8_t shared = *p++;
            uint8_t slen = *p++;
            if (shared + slen <= KB_MAX_WORD) {
                memcpy(cur + shared, p, slen);
                cur_len = (uint8_t)(shared + slen);
                if (edit1) {
                    if (is_edit1_unaccented(cur, cur_len, word, length)) return true;
                } else {
                    if (match_unaccented(cur, cur_len, word, length)) return true;
                }
            }
            p += slen;
        }
    }
    return false;
}

static bool can_be_accented_start(uint8_t c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'c';
}

bool kb_dict_has_unaccented(const kb_dict_t *d, const char *word, uint8_t length) {
    if (!d || !d->block_count || !length || length > KB_MAX_WORD) return false;
    uint8_t first = ms_strip_accent((uint8_t)word[0]);
    uint16_t s, e;
    dict_span(d, first, &s, &e);
    if (scan_span_pred(d, s, e, word, length, false)) return true;
    if (can_be_accented_start(first)) {
        dict_accent_span(d, &s, &e);
        if (scan_span_pred(d, s, e, word, length, false)) return true;
    }
    return false;
}

bool kb_dict_has_edit1(const kb_dict_t *d, const char *word, uint8_t length) {
    if (!d || !d->block_count || length < 3 || length > KB_MAX_WORD) return false;
    uint8_t first = ms_strip_accent((uint8_t)word[0]);
    uint16_t s, e;
    dict_span(d, first, &s, &e);
    if (scan_span_pred(d, s, e, word, length, true)) return true;
    if (can_be_accented_start(first)) {
        dict_accent_span(d, &s, &e);
        if (scan_span_pred(d, s, e, word, length, true)) return true;
    }
    return false;
}

// --- Active global dictionary API ---

bool kb_words_open(const uint8_t *packed) {
    return kb_dict_open(&active_dict, packed);
}

bool kb_words_has(const char *word, uint8_t length) {
    return kb_dict_has(&active_dict, word, length);
}

void kb_words_span(uint8_t first, uint16_t *start, uint16_t *end) {
    dict_span(&active_dict, first, start, end);
}

void kb_words_accent_span(uint16_t *start, uint16_t *end) {
    dict_accent_span(&active_dict, start, end);
}

void kb_words_read_block(uint16_t block, kb_word_fn fn) {
    if (block >= active_dict.block_count) return;
    const uint8_t *p = active_dict.stream + dict_block_off(&active_dict, block);
    uint8_t n = dict_words_in(&active_dict, block);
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
