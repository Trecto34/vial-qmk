#include "words.h"

#include <string.h>

#include "rules.h"
#include "symbols.h"

static kb_dict_t active_dict;
static kb_bloom_t active_bloom;

// Active MKBG sorted bigram table in Flash
static const uint8_t *bg_entries = NULL;
static uint32_t bg_count = 0;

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
    if (!d || !packed) return false;
    bool v3 = (memcmp(packed, "MKW3", 4) == 0);
    bool v2 = (memcmp(packed, "MKW2", 4) == 0);
    if (!v3 && !v2) return false;
    d->word_count = (uint16_t)(packed[4] | (packed[5] << 8));
    d->block_count = (uint16_t)(packed[6] | (packed[7] << 8));
    d->block_size = packed[8];
    d->has_rank = v3;
    if (!d->word_count || !d->block_count || !d->block_size) return false;
    d->offsets_raw = packed + 12;
    d->stream = d->offsets_raw + (uint32_t)d->block_count * 4u;
    return true;
}

uint8_t kb_dict_rank(const kb_dict_t *d, const char *word, uint8_t length) {
    if (!d || !d->block_count || !length || length > KB_MAX_WORD) return 0;
    uint8_t hdr_off = d->has_rank ? 3 : 2;
    uint16_t lo = 0, hi = (uint16_t)(d->block_count - 1);
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi + 1) >> 1);
        const uint8_t *p = d->stream + dict_block_off(d, mid);
        int c = ucmp((const char *)(p + hdr_off), p[1], word, length);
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
        uint8_t rank = d->has_rank ? *p++ : 128;
        if (shared + slen <= KB_MAX_WORD) {
            memcpy(cur + shared, p, slen);
            cur_len = (uint8_t)(shared + slen);
        }
        p += slen;
        int c = ucmp(cur, cur_len, word, length);
        if (c == 0) return rank ? rank : 1;
        if (c > 0) return 0;
    }
    return 0;
}

bool kb_dict_has(const kb_dict_t *d, const char *word, uint8_t length) {
    return kb_dict_rank(d, word, length) != 0;
}

static uint16_t dict_lower_bound_byte(const kb_dict_t *d, uint8_t b0) {
    uint8_t hdr_off = d->has_rank ? 3 : 2;
    uint16_t lo = 0, hi = d->block_count;
    while (lo < hi) {
        uint16_t mid = (uint16_t)((lo + hi) >> 1);
        const uint8_t *p = d->stream + dict_block_off(d, mid);
        if (p[hdr_off] < b0) lo = (uint16_t)(mid + 1);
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
        uint8_t m = 0, pos[2] = {0, 0};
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
            if (d->has_rank) p++;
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
    // First-letter slips/deletions live in the SECOND letter's span (nad->and, otudo->tudo, htere->there)
    if (length >= 4) {
        uint8_t second = ms_strip_accent((uint8_t)word[1]);
        if (second >= 'a' && second <= 'z' && second != first) {
            dict_span(d, second, &s, &e);
            if (scan_span_pred(d, s, e, word, length, true)) return true;
        }
    }
    if (can_be_accented_start(first)) {
        dict_accent_span(d, &s, &e);
        if (scan_span_pred(d, s, e, word, length, true)) return true;
    }
    return false;
}

// Collect the highest-ranked dictionary word exactly 1 edit away (used by the space-shift fixer
// so "reall ygreate" -> "really" + "greate"->"great" and "me uamig" -> "meu" + "amig"->"amigo").
static struct { char typed[KB_MAX_WORD + 1]; char best[KB_MAX_WORD + 1]; uint8_t len, best_len, rank; bool found; } edit1_best;
static void edit1_collect(const char *word, uint8_t length, uint8_t rank) {
    if (edit1_best.found && rank <= edit1_best.rank) return;
    if (is_edit1_unaccented(word, length, edit1_best.typed, edit1_best.len)) {
        memcpy(edit1_best.best, word, length); edit1_best.best[length] = 0;
        edit1_best.best_len = length;
        edit1_best.rank = rank; edit1_best.found = true;
    }
}

bool kb_words_find_edit1(const char *word, uint8_t length, char *out, uint8_t *out_len) {
    if (length < 2 || length > KB_MAX_WORD) return false;
    edit1_best.len = length; edit1_best.rank = 0; edit1_best.found = false;
    memcpy(edit1_best.typed, word, length); edit1_best.typed[length] = 0;
    uint8_t first = ms_strip_accent((uint8_t)word[0]);
    uint16_t s, e;
    dict_span(&active_dict, first, &s, &e);
    for (uint16_t blk = s; blk < e; blk++) kb_words_read_block(blk, edit1_collect);
    if (length >= 4) {
        uint8_t second = ms_strip_accent((uint8_t)word[1]);
        if (second >= 'a' && second <= 'z' && second != first) {
            dict_span(&active_dict, second, &s, &e);
            for (uint16_t blk = s; blk < e; blk++) kb_words_read_block(blk, edit1_collect);
        }
    }
    if (can_be_accented_start(first)) {
        dict_accent_span(&active_dict, &s, &e);
        for (uint16_t blk = s; blk < e; blk++) kb_words_read_block(blk, edit1_collect);
    }
    if (!edit1_best.found) return false;
    memcpy(out, edit1_best.best, edit1_best.best_len + 1);
    *out_len = edit1_best.best_len;
    return true;
}

// --- MKBF Tier-2 validity Bloom filter (0 B RAM, ~3 us O(1) lookup) ---

static uint32_t fnv1a_bytes(const char *s, uint8_t len, uint32_t seed) {
    uint32_t h = seed;
    for (uint8_t i = 0; i < len; i++) {
        h ^= (uint8_t)s[i];
        h *= 0x01000193u;
    }
    return h;
}

bool kb_bloom_open(kb_bloom_t *b, const uint8_t *packed) {
    if (!b) return false;
    b->bits = NULL;
    b->nbits = 0;
    b->k = 0;
    if (!packed || memcmp(packed, "MKBF", 4) != 0) return false;
    b->nbits = (uint32_t)packed[4] | ((uint32_t)packed[5] << 8) | ((uint32_t)packed[6] << 16) | ((uint32_t)packed[7] << 24);
    b->k = packed[8];
    if (!b->nbits || !b->k) return false;
    b->bits = packed + 12;
    return true;
}

bool kb_bloom_has(const kb_bloom_t *b, const char *word, uint8_t length) {
    if (!b || !b->bits || !b->nbits || !length || length > KB_MAX_WORD) return false;
    uint32_t h1 = fnv1a_bytes(word, length, 0x811C9DC5u);
    uint32_t h2 = fnv1a_bytes(word, length, 0x9E3779B9u) | 1u;
    uint32_t nbits = b->nbits;
    // v4.1.1 CRITICAL FIX: h1 + i*h2 overflows uint32 (the Python packer sets bits with
    // unbounded ints), so every probe for i >= 1 read the WRONG bit and the whole Tier-2
    // Bloom silently returned false for valid words. Use 64-bit accumulation.
    uint64_t base = (uint64_t)h1;
    for (uint8_t i = 0; i < b->k; i++) {
        uint32_t bit = (uint32_t)((base + (uint64_t)i * (uint64_t)h2) % nbits);
        if (((b->bits[bit >> 3] >> (bit & 7u)) & 1u) == 0) return false;
    }
    return true;
}

// --- Active global dictionary API ---

bool kb_words_open(const uint8_t *packed) {
    return kb_dict_open(&active_dict, packed);
}

bool kb_words_set_bloom(const uint8_t *packed_bloom) {
    return kb_bloom_open(&active_bloom, packed_bloom);
}

// v4.1.1: is this word in the ACTIVE language's Tier-2 validity Bloom (130k PT / 70k EN
// inflected forms like "levo", "volto", "ligaria")? Such words are valid rare forms:
// the fixer must not "correct" them into more common near-misses ("levo" -> "levou").
bool kb_words_bloom_has(const char *word, uint8_t length) {
    return kb_bloom_has(&active_bloom, word, length);
}

uint8_t kb_words_rank(const char *word, uint8_t length) {
    return kb_dict_rank(&active_dict, word, length);
}

bool kb_words_has(const char *word, uint8_t length) {
    return kb_dict_rank(&active_dict, word, length) != 0 || kb_bloom_has(&active_bloom, word, length);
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
        uint8_t rank = active_dict.has_rank ? *p++ : 128;
        if (shared + slen <= KB_MAX_WORD) {
            memcpy(cur + shared, p, slen);
            cur_len = (uint8_t)(shared + slen);
            fn(cur, cur_len, rank);
        }
        p += slen;
    }
}

// --- MKBG sorted Flash bigram hash table ---

bool kb_bigrams_open(const uint8_t *packed) {
    bg_entries = NULL;
    bg_count = 0;
    if (!packed || memcmp(packed, "MKBG", 4) != 0) return false;
    bg_count = (uint32_t)packed[4] | ((uint32_t)packed[5] << 8) | ((uint32_t)packed[6] << 16) | ((uint32_t)packed[7] << 24);
    bg_entries = packed + 8;
    return true;
}

static uint32_t fnv1a_pair(const char *a, uint8_t al, const char *b, uint8_t bl, uint32_t seed) {
    uint32_t h = seed;
    for (uint8_t i = 0; i < al; i++) { h ^= (uint8_t)a[i]; h *= 0x01000193u; }
    h ^= (uint8_t)' '; h *= 0x01000193u;
    for (uint8_t i = 0; i < bl; i++) { h ^= (uint8_t)b[i]; h *= 0x01000193u; }
    return h;
}

uint8_t kb_bigram_score(const char *prev, uint8_t plen, const char *cur, uint8_t clen) {
    if (!bg_entries || !bg_count || !plen || !clen) return 0;
    uint32_t h32 = fnv1a_pair(prev, plen, cur, clen, 0x811C9DC5u);
    uint32_t lo = 0, hi = bg_count;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        const uint8_t *e = bg_entries + mid * 8u;
        uint32_t mh = (uint32_t)e[0] | ((uint32_t)e[1] << 8) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
        if (mh < h32) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= bg_count) return 0;
    const uint8_t *e = bg_entries + lo * 8u;
    uint32_t mh = (uint32_t)e[0] | ((uint32_t)e[1] << 8) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
    if (mh != h32) return 0;
    uint32_t h2 = fnv1a_pair(prev, plen, cur, clen, 0x9E3779B9u);
    uint16_t h16 = (uint16_t)((h2 >> 16) ^ (h2 & 0xFFFFu));
    uint16_t mh16 = (uint16_t)e[4] | ((uint16_t)e[5] << 8);
    return (mh16 == h16) ? e[6] : 0;
}
