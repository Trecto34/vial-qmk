#include "gru_v4.h"

#include <math.h>
#include <string.h>

#ifdef __arm__
#    include "pico/platform.h"
#    define V4_RAM_FUNC __no_inline_not_in_flash_func
#else
#    define V4_RAM_FUNC(fn) fn
#endif

__attribute__((weak)) void ms_core1_check_pause(void) {}

#define V4_IN_DIM (V4_EMBED + V4_HIDDEN)  // 120 (divisible by 4!)
#define V4_LUT_SIZE 256                   // [-8.0, +8.0] at step 1/16

// SRAM copy of GRU weights (~38.1 KB total -> zero Flash XIP stalls during GRU steps!)
#define V4_GRU_SRAM_BYTES (192u * 120u + 192u * 4u + 96u * 120u + 96u * 4u + 24u * 96u + 24u * 4u + 96u)
static uint8_t gru_sram[V4_GRU_SRAM_BYTES] __attribute__((aligned(4)));

// Precomputed Q14 sigmoid [0..16384] and tanh [-16384..+16384] LUTs for x in [-8, +8] (step 1/16)
static int16_t sig_q14_lut[V4_LUT_SIZE + 1];
static int16_t tanh_q14_lut[V4_LUT_SIZE + 1];

// Cached BOS initial state h_bos = GRU(0, <bos>)
static gru_state_t bos_state;
static bool is_open = false;

// Model metadata & pointers
static uint16_t vocab_size, ng_buckets;
static uint32_t n_hash;
static float s_we, s_ng, s_ob, s_wzr, s_wn, s_wp, s_wlz, b_lz;

// SRAM pointers (GRU core)
static const int8_t *w_zr;   // [192, 120]
static const float  *b_zr;   // [192]
static const int8_t *w_n;    // [96, 120]
static const float  *b_n;    // [96]
static const int8_t *w_p;    // [24, 96]
static const float  *b_p;    // [24]
static const int8_t *w_lz;   // [96]

// Flash XIP pointers (0 bytes SRAM!)
static const int8_t  *q_we;          // [vocab_size, 24]
static const int8_t  *q_ob;          // [vocab_size]
static const int8_t  *q_ng;          // [ng_buckets, 24]
static const uint8_t *sorted_hashes; // [n_hash, 8]: u32 h32, u16 h16, u16 id

static inline uint32_t fnv1a_32_raw(const uint8_t *p, uint8_t len, uint32_t seed) {
    uint32_t h = seed;
    for (uint8_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 0x01000193u;
    }
    return h;
}

static uint16_t lookup_vocab_id(const char *word, uint8_t len) {
    if (!n_hash || !len) return V4_TOK_UNK;
    uint32_t h32 = fnv1a_32_raw((const uint8_t *)word, len, 0x811C9DC5u);
    uint32_t lo = 0, hi = n_hash;
    while (lo < hi) {
        uint32_t mid = (lo + hi) >> 1;
        const uint8_t *e = sorted_hashes + mid * 8u;
        uint32_t mh = (uint32_t)e[0] | ((uint32_t)e[1] << 8) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
        if (mh < h32) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= n_hash) return V4_TOK_UNK;
    const uint8_t *e = sorted_hashes + lo * 8u;
    uint32_t mh = (uint32_t)e[0] | ((uint32_t)e[1] << 8) | ((uint32_t)e[2] << 16) | ((uint32_t)e[3] << 24);
    if (mh != h32) return V4_TOK_UNK;
    uint32_t h2 = fnv1a_32_raw((const uint8_t *)word, len, 0x9E3779B9u);
    uint16_t h16 = (uint16_t)((h2 >> 16) ^ (h2 & 0xFFFFu));
    uint16_t mh16 = (uint16_t)e[4] | ((uint16_t)e[5] << 8);
    if (mh16 != h16) return V4_TOK_UNK;
    return (uint16_t)e[6] | ((uint16_t)e[7] << 8);
}

// Compute effective 24-dim float embedding = word_emb[id] + 0.5 * mean(char_3gram_emb) directly from Flash!
static void compute_word_vec(const char *word, uint8_t len, uint16_t vid, float out[V4_EMBED]) {
    if (vid < vocab_size && vid != V4_TOK_UNK && vid != V4_TOK_PAD) {
        const int8_t *we = q_we + (uint32_t)vid * V4_EMBED;
        for (uint8_t d = 0; d < V4_EMBED; d++) out[d] = (float)we[d] * s_we;
    } else {
        memset(out, 0, V4_EMBED * sizeof(float));
    }

    if (len == 0 || vid == V4_TOK_BOS || vid == V4_TOK_PAD) return;

    // Char 3-grams over '<' + word + '>' (exact match to train_v4_gru.py!)
    uint8_t padded[28];
    uint8_t n = len > 24 ? 24 : len;
    padded[0] = '<';
    memcpy(padded + 1, word, n);
    padded[n + 1] = '>';
    uint8_t plen = (uint8_t)(n + 2);
    uint8_t n_ng = (uint8_t)(plen - 2);
    if (n_ng > 16) n_ng = 16;

    int32_t ng_sum[V4_EMBED];
    memset(ng_sum, 0, sizeof ng_sum);
    uint32_t mask = (uint32_t)(ng_buckets - 1);
    for (uint8_t i = 0; i < n_ng; i++) {
        uint32_t bkt = fnv1a_32_raw(padded + i, 3, 0x811C9DC5u) & mask;
        const int8_t *ge = q_ng + bkt * V4_EMBED;
        for (uint8_t d = 0; d < V4_EMBED; d++) ng_sum[d] += (int32_t)ge[d];
    }
    float ng_scale = (0.5f * s_ng) / (float)n_ng;
    for (uint8_t d = 0; d < V4_EMBED; d++) {
        out[d] += (float)ng_sum[d] * ng_scale;
    }
}

// Ultra-fast SRAM-resident 32-bit word-packed int8 x int16 matvec (4 MACs per 32-bit load, zero XIP stalls!)
static void V4_RAM_FUNC(gru_matvec_core)(const int8_t *row, const int16_t *xv, int32_t *acc, uint16_t inputs, uint16_t outputs) {
    const uint32_t *wp = (const uint32_t *)row;
    uint16_t quads = inputs >> 2;
    for (uint16_t o = 0; o < outputs; o++) {
        const uint32_t *xp = (const uint32_t *)xv;
        int32_t sum = 0;
        uint16_t q = quads;
        do {
            uint32_t w = *wp++;
            uint32_t x01 = *xp++;
            uint32_t x23 = *xp++;
            int32_t w0 = (int8_t)w;
            int32_t w1 = (int8_t)(w >> 8);
            int32_t w2 = (int8_t)(w >> 16);
            int32_t w3 = (int32_t)w >> 24;
            int32_t x0 = (int16_t)x01;
            int32_t x1 = (int32_t)x01 >> 16;
            int32_t x2 = (int16_t)x23;
            int32_t x3 = (int32_t)x23 >> 16;
            sum += w0 * x0 + w1 * x1 + w2 * x2 + w3 * x3;
        } while (--q);
        acc[o] = sum;
    }
}

static inline int16_t lut_lookup(const int16_t *lut, float x) {
    if (x <= -8.0f) return lut[0];
    if (x >= 8.0f) return lut[V4_LUT_SIZE];
    float f = (x + 8.0f) * 16.0f;
    int idx = (int)f;
    if (idx >= V4_LUT_SIZE) return lut[V4_LUT_SIZE];
    float frac = f - (float)idx;
    return (int16_t)(lut[idx] + (int32_t)((float)(lut[idx + 1] - lut[idx]) * frac));
}

static void gru_step_vec(const gru_state_t *in, const float x_vec[V4_EMBED], gru_state_t *out) {
    // Pack [x, h] into int16 Q14 vector (120 elements): x scaled to Q14 (clamp [-1.99, +1.99])!
    // Wait: x_vec values are typically in [-1.5, +1.5]; use dynamic power-of-2 shift if max > 1.9!
    static int16_t xh[V4_IN_DIM] __attribute__((aligned(4)));
    static int32_t acc_zr[2 * V4_HIDDEN];
    static int32_t acc_n[V4_HIDDEN];
    static int16_t z_q14[V4_HIDDEN];

    float max_x = 1.0f;
    for (uint8_t d = 0; d < V4_EMBED; d++) {
        float a = x_vec[d] < 0.0f ? -x_vec[d] : x_vec[d];
        if (a > max_x) max_x = a;
    }
    // Scale both x and h onto common unit scale: x_s = max_x / 16384.0f (so h_scaled = h / max_x)
    float inv_s = 16384.0f / max_x;
    float x_scale = max_x * (1.0f / 16384.0f);
    for (uint8_t d = 0; d < V4_EMBED; d++) {
        float v = x_vec[d] * inv_s;
        xh[d] = (int16_t)(v >= 0.0f ? (v + 0.5f) : (v - 0.5f));
    }
    int32_t h_mul_q14 = (int32_t)((16384.0f / max_x) + 0.5f);
    for (uint8_t i = 0; i < V4_HIDDEN; i++) {
        xh[V4_EMBED + i] = (int16_t)(((int32_t)in->h[i] * h_mul_q14 + 8192) >> 14);
    }

    ms_core1_check_pause();
    gru_matvec_core(w_zr, xh, acc_zr, V4_IN_DIM, 2 * V4_HIDDEN);

    float zr_scale = x_scale * s_wzr;
    for (uint8_t i = 0; i < V4_HIDDEN; i++) {
        z_q14[i] = lut_lookup(sig_q14_lut, (float)acc_zr[i] * zr_scale + b_zr[i]);
        int16_t r_q14 = lut_lookup(sig_q14_lut, (float)acc_zr[V4_HIDDEN + i] * zr_scale + b_zr[V4_HIDDEN + i]);
        // Replace h slot in xh with (r * h) scaled by h_mul_q14!
        int32_t rh_q14 = ((int32_t)r_q14 * (int32_t)in->h[i] + 8192) >> 14;
        xh[V4_EMBED + i] = (int16_t)((rh_q14 * h_mul_q14 + 8192) >> 14);
    }

    ms_core1_check_pause();
    gru_matvec_core(w_n, xh, acc_n, V4_IN_DIM, V4_HIDDEN);

    float n_scale = x_scale * s_wn;
    for (uint8_t i = 0; i < V4_HIDDEN; i++) {
        int16_t n_q14 = lut_lookup(tanh_q14_lut, (float)acc_n[i] * n_scale + b_n[i]);
        int32_t z = z_q14[i];
        int32_t h_new = ((16384 - z) * (int32_t)n_q14 + z * (int32_t)in->h[i] + 8192) >> 14;
        if (h_new > 16384) h_new = 16384;
        if (h_new < -16384) h_new = -16384;
        out->h[i] = (int16_t)h_new;
    }
}

bool gru_v4_open(const uint8_t *packed) {
    is_open = false;
    if (!packed || memcmp(packed, "MKG4", 4) != 0) return false;
    vocab_size = (uint16_t)(packed[4] | (packed[5] << 8));
    ng_buckets = (uint16_t)(packed[6] | (packed[7] << 8));
    uint8_t emb = packed[8], hid = packed[9];
    if (emb != V4_EMBED || hid != V4_HIDDEN || !vocab_size || (ng_buckets & (ng_buckets - 1))) return false;
    n_hash = (uint32_t)packed[12] | ((uint32_t)packed[13] << 8) | ((uint32_t)packed[14] << 16) | ((uint32_t)packed[15] << 24);

    float sc[8];
    memcpy(sc, packed + 16, sizeof sc);
    s_we = sc[0]; s_ng = sc[1]; s_ob = sc[2]; s_wzr = sc[3];
    s_wn = sc[4]; s_wp = sc[5]; s_wlz = sc[6]; b_lz = sc[7];

    // Copy GRU core weights (~38.1 KB) into zero-wait-state SRAM!
    const uint8_t *gru_src = packed + 48;
    memcpy(gru_sram, gru_src, V4_GRU_SRAM_BYTES);

    const uint8_t *p = gru_sram;
    w_zr = (const int8_t *)p; p += 192u * 120u;
    b_zr = (const float *)p;  p += 192u * 4u;
    w_n  = (const int8_t *)p; p += 96u * 120u;
    b_n  = (const float *)p;  p += 96u * 4u;
    w_p  = (const int8_t *)p; p += 24u * 96u;
    b_p  = (const float *)p;  p += 24u * 4u;
    w_lz = (const int8_t *)p; p += 96u;

    // Flash XIP tables (0 bytes SRAM!)
    const uint8_t *fp = gru_src + V4_GRU_SRAM_BYTES;
    q_we = (const int8_t *)fp; fp += (uint32_t)vocab_size * V4_EMBED;
    q_ob = (const int8_t *)fp; fp += (uint32_t)vocab_size;
    q_ng = (const int8_t *)fp; fp += (uint32_t)ng_buckets * V4_EMBED;
    sorted_hashes = fp;

    // Build sigmoid & tanh LUTs
    for (int i = 0; i <= V4_LUT_SIZE; i++) {
        if ((i & 31) == 0) ms_core1_check_pause();
        float x = -8.0f + (float)i / 16.0f;
        sig_q14_lut[i] = (int16_t)lrintf((1.0f / (1.0f + expf(-x))) * 16384.0f);
        tanh_q14_lut[i] = (int16_t)lrintf(tanhf(x) * 16384.0f);
    }

    // Precompute initial BOS state once!
    gru_state_t zero;
    memset(&zero, 0, sizeof zero);
    float bos_vec[V4_EMBED];
    compute_word_vec("", 0, V4_TOK_BOS, bos_vec);
    gru_step_vec(&zero, bos_vec, &bos_state);

    is_open = true;
    return true;
}

bool gru_v4_ready(void) { return is_open; }

void gru_v4_reset_bos(gru_state_t *st) {
    *st = bos_state;
}

void gru_v4_predict(const gru_state_t *st, gru_pred_t *pred) {
    static int32_t acc_p[V4_EMBED];
    gru_matvec_core(w_p, st->h, acc_p, V4_HIDDEN, V4_EMBED);
    float pscale = (1.0f / 16384.0f) * s_wp;
    for (uint8_t d = 0; d < V4_EMBED; d++) {
        pred->proj[d] = (float)acc_p[d] * pscale + b_p[d];
    }
    int32_t lz_acc = 0;
    for (uint8_t i = 0; i < V4_HIDDEN; i++) lz_acc += (int32_t)w_lz[i] * (int32_t)st->h[i];
    pred->logz = (float)lz_acc * ((1.0f / 16384.0f) * s_wlz) + b_lz;
}

float gru_v4_score_id(const gru_pred_t *pred, uint16_t tok_id) {
    if (!is_open || tok_id >= vocab_size) return -20.0f;
    float vec[V4_EMBED];
    // For special IDs (punct / por_que / por_quê), pass their exact byte string for 3-gram consistency!
    if (tok_id == V4_TOK_PERIOD) compute_word_vec(".", 1, tok_id, vec);
    else if (tok_id == V4_TOK_QMARK) compute_word_vec("?", 1, tok_id, vec);
    else if (tok_id == V4_TOK_EXCL) compute_word_vec("!", 1, tok_id, vec);
    else if (tok_id == V4_TOK_COMMA) compute_word_vec(",", 1, tok_id, vec);
    else if (tok_id == V4_TOK_POR_QUE) compute_word_vec("por que", 7, tok_id, vec);
    else if (tok_id == V4_TOK_POR_QUE_C) compute_word_vec("por qu\x85", 7, tok_id, vec);
    else compute_word_vec("", 0, tok_id, vec);

    float dot = 0.0f;
    for (uint8_t d = 0; d < V4_EMBED; d++) dot += pred->proj[d] * vec[d];
    return dot + (float)q_ob[tok_id] * s_ob - pred->logz;
}

float gru_v4_score(const gru_pred_t *pred, const char *word, uint8_t len, uint8_t mkw3_rank) {
    if (!is_open || !len) return -20.0f;
    uint16_t vid = lookup_vocab_id(word, len);
    float vec[V4_EMBED];
    if (vid == V4_TOK_UNK || vid >= vocab_size) {
        // OOV: never extrapolate with raw hashed 3-gram vectors (untrained buckets explode the dot
        // product and score junk above every real word, e.g. lp("dimeed") > lp("dimmed") in context).
        // Score = calibrated unigram prior only. Contextual discrimination stays with in-vocab candidates.
        memset(vec, 0, sizeof vec);
    } else {
        compute_word_vec(word, len, vid, vec);
    }
    float dot = 0.0f;
    for (uint8_t d = 0; d < V4_EMBED; d++) dot += pred->proj[d] * vec[d];
    float bias;
    if (vid != V4_TOK_UNK && vid < vocab_size) {
        bias = (float)q_ob[vid] * s_ob;
    } else {
        // Calibrated unigram prior for OOV long-tail words based on MKW3 frequency rank (0..255)
        bias = -10.5f + ((float)mkw3_rank * (4.0f / 255.0f));
    }
    return dot + bias - pred->logz;
}

void gru_v4_step(const gru_state_t *in, const char *word, uint8_t len, gru_state_t *out) {
    if (!is_open) { *out = *in; return; }
    uint16_t vid = lookup_vocab_id(word, len);
    float vec[V4_EMBED];
    compute_word_vec(word, len, vid, vec);
    gru_step_vec(in, vec, out);
}

void gru_v4_step_id(const gru_state_t *in, uint16_t tok_id, gru_state_t *out) {
    if (!is_open || tok_id >= vocab_size) { *out = *in; return; }
    float vec[V4_EMBED];
    if (tok_id == V4_TOK_PERIOD) compute_word_vec(".", 1, tok_id, vec);
    else if (tok_id == V4_TOK_QMARK) compute_word_vec("?", 1, tok_id, vec);
    else if (tok_id == V4_TOK_EXCL) compute_word_vec("!", 1, tok_id, vec);
    else if (tok_id == V4_TOK_COMMA) compute_word_vec(",", 1, tok_id, vec);
    else if (tok_id == V4_TOK_POR_QUE) compute_word_vec("por que", 7, tok_id, vec);
    else if (tok_id == V4_TOK_POR_QUE_C) compute_word_vec("por qu\x85", 7, tok_id, vec);
    else compute_word_vec("", 0, tok_id, vec);
    gru_step_vec(in, vec, out);
}
