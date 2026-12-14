#include "model.h"

#include <math.h>
#include <string.h>

#ifdef __arm__
#    include "pico/platform.h"
#    define MS_RAM_FUNC __no_inline_not_in_flash_func
#else
#    define MS_RAM_FUNC(fn) fn
#endif

#ifndef MS_MAX_WIDTH
#    define MS_MAX_WIDTH 24
#endif
#ifndef MS_MAX_LAYERS
#    define MS_MAX_LAYERS 5
#endif
#ifndef MS_MAX_HIDDEN
#    define MS_MAX_HIDDEN 64
#endif
#ifndef MS_MODEL_RAM_BYTES
#    define MS_MODEL_RAM_BYTES 170000
#endif
#define MS_MAX_DIM (MS_MAX_HIDDEN > MS_MAX_WIDTH ? MS_MAX_HIDDEN : MS_MAX_WIDTH)

typedef struct {
    float step;
    const float *row_scales;  // non-NULL for MKS4 per-row Q4 matrices
    const int8_t *numbers;    // int8 weights (MKS1) or offset-binary uint4 packed nibbles (MKS4)
} table_t;

enum { Q, K, V, O, GATE, UP, DOWN, LINEARS };

typedef struct {
    table_t attention_norm, mlp_norm, linear[LINEARS];
} layer_t;

// Block-floating-point vector: real value of element i is v[i] * scale.
// Keeping scale as ONE float per vector means 0 float ops per element inside inner loops!
typedef struct {
    int16_t v[MS_MAX_DIM];
    float scale;
} qvec_t;

static uint8_t vocab, width, layers, heads, hidden, head_size, length;
static bool fast_mode = true;
static bool is_q4_model = false;
static float shrink;
static float turn[MS_MAX_WIDTH / 2];

// Precomputed integer RoPE tables in Q14 (1.0 == 16384): zero float in rotate()!
static int16_t rope_cos_q14[MS_CONTEXT][MS_MAX_WIDTH / 2];
static int16_t rope_sin_q14[MS_CONTEXT][MS_MAX_WIDTH / 2];

// Precomputed integer exp(-x) LUT for x in [0, 16) in Q4 (step = 1/16), output in Q15 (0..32767)
#define EXP_LUT_SIZE 256
static uint16_t exp_q15_lut[EXP_LUT_SIZE + 1];

// Precomputed integer silu(x) LUT for x in [-8, +8] in Q4 (step = 1/16), output in Q11 (1.0 == 2048)
// Range of silu([-8, 8]) is [-0.28, +8.0], fits easily in int16 Q11 (-570 .. +16384)
#define SILU_LUT_SIZE 256
static int16_t silu_q11_lut[SILU_LUT_SIZE + 1];

static table_t symbols, final_norm;
static layer_t stack[MS_MAX_LAYERS];

// Zero-wait-state SRAM copy of packed model weights (avoids RP2040 16KB XIP cache thrashing)
static uint8_t model_ram[MS_MODEL_RAM_BYTES] __attribute__((aligned(4)));

// KV cache in int8 (halves SRAM from 76.8 KB -> 38.4 KB so 100% of S1 weights fit in SRAM!)
static int8_t keys[MS_MAX_LAYERS][MS_CONTEXT][MS_MAX_WIDTH];
static int8_t values[MS_MAX_LAYERS][MS_CONTEXT][MS_MAX_WIDTH];
static float key_scale[MS_MAX_LAYERS][MS_CONTEXT], value_scale[MS_MAX_LAYERS][MS_CONTEXT];

__attribute__((weak)) void ms_core1_check_pause(void) {}

static const uint8_t *ms_flash_base = NULL;
static uint32_t ms_ram_cached = 0;

static const uint8_t *take(const uint8_t *at, table_t *table, uint32_t count) {
    memcpy(&table->step, at, 4);
    table->row_scales = NULL;
    uint32_t off = (uint32_t)(at + 4 - ms_flash_base);
    if (off + count <= ms_ram_cached) {
        table->numbers = (const int8_t *)(model_ram + off);
    } else {
        table->numbers = (const int8_t *)(at + 4);
    }
    return at + 4 + count;
}

static const uint8_t *take_q4(const uint8_t *at, table_t *table, uint16_t inputs, uint16_t outputs) {
    uint32_t scale_bytes = (uint32_t)outputs * 4u;
    uint32_t weight_bytes = (uint32_t)outputs * (uint32_t)(inputs >> 1);
    uint32_t off_s = (uint32_t)(at - ms_flash_base);
    uint32_t off_w = off_s + scale_bytes;
    table->step = 0.0f;
    if (off_w + weight_bytes <= ms_ram_cached) {
        table->row_scales = (const float *)(model_ram + off_s);
        table->numbers = (const int8_t *)(model_ram + off_w);
    } else {
        table->row_scales = (const float *)at;
        table->numbers = (const int8_t *)(at + scale_bytes);
    }
    return at + scale_bytes + weight_bytes;
}

static void shape(uint8_t i, uint16_t *inputs, uint16_t *outputs) {
    *inputs = i == DOWN ? hidden : width;
    *outputs = i == GATE || i == UP ? hidden : width;
}

static uint32_t packed_size_mks1(uint8_t v, uint8_t w, uint8_t l, uint8_t h) {
    uint32_t n = 16 + (4 + (uint32_t)v * w);
    for (uint8_t k = 0; k < l; k++) {
        n += (4 + w) + 4 * (4 + (uint32_t)w * w);
        n += (4 + w) + 3 * (4 + (uint32_t)w * h);
    }
    n += (4 + w);
    return n;
}

static uint32_t packed_size_mks4(uint8_t v, uint8_t w, uint8_t l, uint8_t h) {
    uint32_t n = 16 + (4 + (uint32_t)v * w);
    for (uint8_t k = 0; k < l; k++) {
        n += (4 + w) + 4 * ((uint32_t)w * 4u + (uint32_t)w * (w >> 1));
        n += (4 + w)
           + 2 * ((uint32_t)h * 4u + (uint32_t)h * (w >> 1))
           + ((uint32_t)w * 4u + (uint32_t)w * (h >> 1));
    }
    n += (4 + w);
    return n;
}

bool ms_open(const uint8_t *packed) {
    bool q4 = (memcmp(packed, "MKS4", 4) == 0);
    if (!q4 && memcmp(packed, "MKS1", 4) != 0) return false;
    vocab = packed[4], width = packed[5], layers = packed[6], heads = packed[7], hidden = packed[8];
    if (vocab == 0 || vocab > MS_SYMBOLS || packed[9] != MS_CONTEXT) return false;
    if (width > MS_MAX_WIDTH || layers > MS_MAX_LAYERS || hidden > MS_MAX_HIDDEN) return false;
    if (!heads || width % heads || (width / heads) % 2) return false;
    if (q4 && ((width & 7u) || (hidden & 7u))) return false;

    is_q4_model = q4;
    uint32_t total_bytes = q4 ? packed_size_mks4(vocab, width, layers, hidden)
                              : packed_size_mks1(vocab, width, layers, hidden);
    ms_flash_base = packed;
    ms_ram_cached = total_bytes <= MS_MODEL_RAM_BYTES ? total_bytes : MS_MODEL_RAM_BYTES;
    memcpy(model_ram, packed, ms_ram_cached);

    float theta;
    memcpy(&theta, packed + 12, 4);
    const uint8_t *at = packed + 16;
    at = take(at, &symbols, (uint32_t)vocab * width);
    for (uint8_t l = 0; l < layers; l++) {
        at = take(at, &stack[l].attention_norm, width);
        for (uint8_t i = Q; i <= O; i++) {
            at = q4 ? take_q4(at, &stack[l].linear[i], width, width)
                    : take(at, &stack[l].linear[i], (uint32_t)width * width);
        }
        at = take(at, &stack[l].mlp_norm, width);
        for (uint8_t i = GATE; i <= DOWN; i++) {
            uint16_t inputs, outputs;
            shape(i, &inputs, &outputs);
            at = q4 ? take_q4(at, &stack[l].linear[i], inputs, outputs)
                    : take(at, &stack[l].linear[i], (uint32_t)inputs * outputs);
        }
    }
    take(at, &final_norm, width);
    head_size = width / heads;
    shrink = 1.0f / sqrtf((float)head_size);
    uint8_t half = head_size / 2;
    for (uint8_t j = 0; j < half; j++) {
        ms_core1_check_pause();
        turn[j] = powf(theta, -2.0f * j / head_size);
        for (uint8_t p = 0; p < MS_CONTEXT; p++) {
            float angle = p * turn[j];
            rope_cos_q14[p][j] = (int16_t)lrintf(cosf(angle) * 16384.0f);
            rope_sin_q14[p][j] = (int16_t)lrintf(sinf(angle) * 16384.0f);
        }
    }
    for (int i = 0; i <= EXP_LUT_SIZE; i++) {
        if ((i & 31) == 0) ms_core1_check_pause();
        float e = expf(-(float)i / 16.0f);
        int v = (int)(e * 32767.0f + 0.5f);
        if (v > 32767) v = 32767;
        exp_q15_lut[i] = (uint16_t)v;
    }
    for (int i = 0; i <= SILU_LUT_SIZE; i++) {
        if ((i & 31) == 0) ms_core1_check_pause();
        float x = -8.0f + (float)i / 16.0f;
        float s = x / (1.0f + expf(-x));
        silu_q11_lut[i] = (int16_t)lrintf(s * 2048.0f);
    }
    length = 0;
    return true;
}

uint8_t ms_length(void) { return length; }
void ms_truncate(uint8_t keep) { if (keep < length) length = keep; }
void ms_set_fast_matmul(bool fast) { fast_mode = fast; }

// Fast integer shift-normalization of int32 accumulator array into int16 qvec_t (zero float per element!)
// Target peak magnitude ~8192..16383 so downstream ops have plenty of headroom without overflow.
static void pack_i32_to_qvec(const int32_t *acc, uint16_t n, float unit_scale, qvec_t *out) {
    uint32_t mx = 0;
    for (uint16_t i = 0; i < n; i++) {
        int32_t v = acc[i];
        uint32_t a = (uint32_t)(v < 0 ? -v : v);
        if (a > mx) mx = a;
    }
    if (mx == 0) {
        memset(out->v, 0, n * sizeof(int16_t));
        out->scale = 1e-12f;
        return;
    }
    // Find shift so mx >> shift is in [8192, 16383] (or shift left if mx < 8192)
    int shift = 0;
    if (mx > 16383u) {
        uint32_t t = mx;
        while (t > 16383u) { t >>= 1; shift++; }
        int32_t half = 1 << (shift - 1);
        for (uint16_t i = 0; i < n; i++) {
            int32_t v = acc[i];
            out->v[i] = (int16_t)((v >= 0 ? (v + half) : (v - half)) >> shift);
        }
        out->scale = unit_scale * (float)(1u << shift);
    } else {
        uint32_t t = mx;
        while (t < 8192u && shift < 14) { t <<= 1; shift++; }
        for (uint16_t i = 0; i < n; i++) {
            out->v[i] = (int16_t)(acc[i] << shift);
        }
        // 1 / (1 << shift) is exact in IEEE-754!
        out->scale = ldexpf(unit_scale, -shift);
    }
}

// Pure integer RMSNorm: out = rmsnorm(x) * gain. Zero float per element!
static void q_normalize(const table_t *gain, const qvec_t *x, qvec_t *out) {
    static int32_t tmp[MS_MAX_WIDTH];
    // Shift right 2 before squaring -> max 4096^2 * 255 < UINT32_MAX (never overflows even at width=255!)
    uint32_t sum_sq = 0;
    for (uint8_t i = 0; i < width; i++) {
        int32_t v = x->v[i] >> 2;
        sum_sq += (uint32_t)(v * v);
    }
    const int8_t *g = gain->numbers;
    for (uint8_t i = 0; i < width; i++) {
        tmp[i] = (int32_t)x->v[i] * (int32_t)g[i];
    }
    float mean_sq = (float)sum_sq * (16.0f / (float)width) * (x->scale * x->scale) + 1e-6f;
    // Fast Quake rsqrt (2 Newton steps) -> zero sqrtf!
    union { float f; uint32_t u; } u = { mean_sq };
    u.u = 0x5f3759dfu - (u.u >> 1);
    float inv_rms = u.f;
    float halfm = 0.5f * mean_sq;
    inv_rms = inv_rms * (1.5f - halfm * inv_rms * inv_rms);
    inv_rms = inv_rms * (1.5f - halfm * inv_rms * inv_rms);

    float unit = x->scale * inv_rms * gain->step;
    pack_i32_to_qvec(tmp, width, unit, out);
}

// Ultra-fast SRAM-resident 32-bit word-packed int8 x int16 matmul (zero XIP cache misses!).
static void MS_RAM_FUNC(q_multiply_core)(const int8_t *row, const int16_t *xv, int32_t *acc, uint16_t inputs, uint16_t outputs) {
    if (((uintptr_t)row & 3u) == 0 && (inputs & 3u) == 0) {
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
        return;
    }
    for (uint16_t o = 0; o < outputs; o++, row += inputs) {
        int32_t sum = 0;
        for (uint16_t i = 0; i < inputs; i++) sum += (int32_t)row[i] * xv[i];
        acc[o] = sum;
    }
}

// Ultra-fast SRAM-resident 32-bit word-packed offset-binary Q4 (8 weights/load!) x int16 matmul.
// Uses dot(q - 8, x) = dot(q, x) - 8 * sum(x) -> ZERO nibble sign extension on ARM Cortex-M0+!
static void MS_RAM_FUNC(q4_multiply_core)(const uint8_t *packed, const int16_t *xv, int32_t *acc, uint16_t inputs, uint16_t outputs) {
    int32_t sum_x = 0;
    for (uint16_t i = 0; i < inputs; i++) sum_x += xv[i];
    int32_t bias = sum_x << 3;
    const uint32_t *wp = (const uint32_t *)packed;
    uint16_t octs = inputs >> 3;
    for (uint16_t o = 0; o < outputs; o++) {
        const int16_t *xp = xv;
        int32_t sum = -bias;
        uint16_t k = octs;
        do {
            uint32_t w = *wp++;
            sum += (int32_t)(w & 0xFu) * xp[0];
            sum += (int32_t)((w >> 4) & 0xFu) * xp[1];
            sum += (int32_t)((w >> 8) & 0xFu) * xp[2];
            sum += (int32_t)((w >> 12) & 0xFu) * xp[3];
            sum += (int32_t)((w >> 16) & 0xFu) * xp[4];
            sum += (int32_t)((w >> 20) & 0xFu) * xp[5];
            sum += (int32_t)((w >> 24) & 0xFu) * xp[6];
            sum += (int32_t)(w >> 28) * xp[7];
            xp += 8;
        } while (--k);
        acc[o] = sum;
    }
}

// Pure integer matmul: MKS1 int8 or MKS4 per-row Q4 weights x int16 qvec -> int16 qvec
static void q_multiply(const table_t *weights, const qvec_t *x, qvec_t *out, uint16_t inputs, uint16_t outputs) {
    static int32_t acc[MS_MAX_DIM];
    if (weights->row_scales) {
        static float scaled[MS_MAX_DIM];
        q4_multiply_core((const uint8_t *)weights->numbers, x->v, acc, inputs, outputs);
        float max_a = 0.0f;
        const float *rs = weights->row_scales;
        for (uint16_t o = 0; o < outputs; o++) {
            float v = (float)acc[o] * rs[o];
            scaled[o] = v;
            float a = v < 0.0f ? -v : v;
            if (a > max_a) max_a = a;
        }
        if (max_a <= 1e-20f) {
            memset(out->v, 0, outputs * sizeof(int16_t));
            out->scale = 1e-12f;
            return;
        }
        float inv = 16000.0f / max_a;
        for (uint16_t o = 0; o < outputs; o++) {
            float vf = scaled[o] * inv;
            out->v[o] = (int16_t)(vf >= 0.0f ? (vf + 0.5f) : (vf - 0.5f));
        }
        out->scale = x->scale * (max_a * (1.0f / 16000.0f));
        return;
    }
    q_multiply_core(weights->numbers, x->v, acc, inputs, outputs);
    pack_i32_to_qvec(acc, outputs, x->scale * weights->step, out);
}

// Pure integer RoPE in Q14: zero float!
static void q_rotate(qvec_t *v, uint8_t position) {
    uint8_t half = head_size / 2;
    const int16_t *cs = rope_cos_q14[position];
    const int16_t *sn = rope_sin_q14[position];
    for (uint8_t h = 0; h < heads; h++) {
        int16_t *head = v->v + h * head_size;
        for (uint8_t j = 0; j < half; j++) {
            int32_t c = cs[j], s = sn[j];
            int32_t a = head[j], b = head[j + half];
            // v->v is in [-16384, 16384], cos/sin in [-16384, 16384] -> |a*c - b*s| <= 1.414 * 16384^2
            // Shift by 15 instead of 14 so output stays <= 11585 (never overflows int16!) and double scale once!
            head[j]        = (int16_t)((a * c - b * s + 16384) >> 15);
            head[j + half] = (int16_t)((b * c + a * s + 16384) >> 15);
        }
    }
    v->scale *= 2.0f;
}

// Pure integer residual add: a = a + b. Zero float per element!
static void q_add(qvec_t *a, const qvec_t *b, uint16_t n) {
    static int32_t tmp[MS_MAX_DIM];
    float max_s = a->scale > b->scale ? a->scale : b->scale;
    if (max_s <= 1e-20f) return;
    // Scale both to Q12 relative to max_s (just 2 float ops for the whole vector!)
    int32_t fa = (int32_t)((a->scale / max_s) * 4096.0f + 0.5f);
    int32_t fb = (int32_t)((b->scale / max_s) * 4096.0f + 0.5f);
    for (uint16_t i = 0; i < n; i++) {
        tmp[i] = (int32_t)a->v[i] * fa + (int32_t)b->v[i] * fb;
    }
    pack_i32_to_qvec(tmp, n, max_s * (1.0f / 4096.0f), a);
}

// Pure integer exp(-diff) where diff_q8 >= 0 is Q8 fixed-point (256 == 1.0). Returns Q15 (0..32767).
static inline uint16_t fast_exp_q8(int32_t diff_q8) {
    if (diff_q8 <= 0) return 32767;
    if (diff_q8 >= (EXP_LUT_SIZE << 4)) return 0;
    int idx = diff_q8 >> 4;        // integer index in [0..255] (step 1/16)
    int frac = diff_q8 & 15;       // fractional part in [0..15]
    uint16_t y0 = exp_q15_lut[idx];
    uint16_t y1 = exp_q15_lut[idx + 1];
    return (uint16_t)(y0 - (((uint32_t)(y0 - y1) * (uint32_t)frac) >> 4));
}

// Pure integer SiLU(gate) * up! Zero float per element!
static void q_silu_mul(const qvec_t *gate, const qvec_t *up, qvec_t *out, uint16_t n) {
    static int32_t tmp[MS_MAX_HIDDEN];
    // Convert gate->v[i] to Q8 real value: gate_real * 256 = gate->v[i] * (gate->scale * 256)
    // Represent (gate->scale * 256) in Q16 integer!
    int32_t gmul_q20 = (int32_t)(gate->scale * (256.0f * 1048576.0f) + 0.5f);
    for (uint16_t i = 0; i < n; i++) {
        int32_t x_q8 = (int32_t)(((int64_t)gate->v[i] * gmul_q20) >> 20);  // real * 256
        int32_t s_q11;
        if (x_q8 <= -2048) {  // <= -8.0
            s_q11 = 0;
        } else if (x_q8 >= 2048) {  // >= +8.0 -> silu(x) ~= x
            s_q11 = x_q8 << 3;  // Q8 -> Q11
        } else {
            int32_t shifted = x_q8 + 2048;  // [0..4096)
            int idx = shifted >> 4;         // [0..255]
            int frac = shifted & 15;
            int32_t y0 = silu_q11_lut[idx];
            int32_t y1 = silu_q11_lut[idx + 1];
            s_q11 = y0 + (((y1 - y0) * frac) >> 4);
        }
        // s_q11 is in [-570 .. +16384+] (or up to ~65k if x>8), up->v[i] <= 16383 -> fits int32!
        tmp[i] = s_q11 * (int32_t)up->v[i];
    }
    pack_i32_to_qvec(tmp, n, up->scale * (1.0f / 2048.0f), out);
}

// Reference float helpers (kept ONLY for MS_STAT float= comparison benchmark!)
static void ref_normalize(const table_t *gain, const float *x, float *out) {
    float squares = 0;
    for (uint8_t i = 0; i < width; i++) squares += x[i] * x[i];
    float scale = 1.0f / sqrtf(squares / width + 1e-6f);
    for (uint8_t i = 0; i < width; i++) out[i] = x[i] * scale * (gain->step * gain->numbers[i]);
}
static void ref_multiply(const table_t *weights, const float *x, float *out, uint16_t inputs, uint16_t outputs) {
    const int8_t *row = weights->numbers;
    for (uint16_t o = 0; o < outputs; o++, row += inputs) {
        float sum = 0;
        for (uint16_t i = 0; i < inputs; i++) sum += row[i] * x[i];
        out[o] = sum * weights->step;
    }
}
static void ref_rotate(float *v, uint8_t position) {
    uint8_t half = head_size / 2;
    for (uint8_t h = 0; h < heads; h++) {
        float *head = v + h * head_size;
        for (uint8_t j = 0; j < half; j++) {
            float angle = position * turn[j], c = cosf(angle), s = sinf(angle);
            float a = head[j], b = head[j + half];
            head[j] = a * c - b * s;
            head[j + half] = b * c + a * s;
        }
    }
}
static void ref_keep(const float *v, int8_t *out, float *scale) {
    float largest = 1e-12f;
    for (uint8_t i = 0; i < width; i++) {
        float size = fabsf(v[i]);
        if (size > largest) largest = size;
    }
    *scale = largest / 127.0f;
    for (uint8_t i = 0; i < width; i++) {
        float n = v[i] / *scale;
        out[i] = (int8_t)(n + (n < 0 ? -0.5f : 0.5f));
    }
}

static void ms_step_float_ref(uint8_t symbol, float next[MS_SYMBOLS]) {
    static float x[MS_MAX_WIDTH], h[MS_MAX_WIDTH], q[MS_MAX_WIDTH], k[MS_MAX_WIDTH], v[MS_MAX_WIDTH];
    static float mixed[MS_MAX_WIDTH], part[MS_MAX_WIDTH], gate[MS_MAX_HIDDEN], up[MS_MAX_HIDDEN];
    static float weights[MS_CONTEXT];
    uint8_t at = length++;

    for (uint8_t i = 0; i < width; i++) x[i] = symbols.step * symbols.numbers[symbol * width + i];
    for (uint8_t l = 0; l < layers; l++) {
        ms_core1_check_pause();
        const layer_t *layer = &stack[l];
        ref_normalize(&layer->attention_norm, x, h);
        ref_multiply(&layer->linear[Q], h, q, width, width);
        ref_multiply(&layer->linear[K], h, k, width, width);
        ref_multiply(&layer->linear[V], h, v, width, width);
        ref_rotate(q, at);
        ref_rotate(k, at);
        ref_keep(k, keys[l][at], &key_scale[l][at]);
        ref_keep(v, values[l][at], &value_scale[l][at]);
        for (uint8_t head = 0; head < heads; head++) {
            uint8_t from = head * head_size;
            float best = -1e30f, total = 0;
            for (uint8_t t = 0; t <= at; t++) {
                float dot = 0;
                for (uint8_t i = 0; i < head_size; i++) dot += q[from + i] * keys[l][t][from + i];
                weights[t] = dot * key_scale[l][t] * shrink;
                if (weights[t] > best) best = weights[t];
            }
            for (uint8_t t = 0; t <= at; t++) total += weights[t] = expf(weights[t] - best);
            for (uint8_t i = 0; i < head_size; i++) {
                float sum = 0;
                for (uint8_t t = 0; t <= at; t++) sum += weights[t] * values[l][t][from + i] * value_scale[l][t];
                mixed[from + i] = sum / total;
            }
        }
        ref_multiply(&layer->linear[O], mixed, part, width, width);
        for (uint8_t i = 0; i < width; i++) x[i] += part[i];
        ref_normalize(&layer->mlp_norm, x, h);
        ref_multiply(&layer->linear[GATE], h, gate, width, hidden);
        ref_multiply(&layer->linear[UP], h, up, width, hidden);
        for (uint8_t i = 0; i < hidden; i++) gate[i] = (gate[i] / (1.0f + expf(-gate[i]))) * up[i];
        ref_multiply(&layer->linear[DOWN], gate, part, hidden, width);
        for (uint8_t i = 0; i < width; i++) x[i] += part[i];
    }
    ref_normalize(&final_norm, x, h);
    ref_multiply(&symbols, h, next, width, vocab);
    float best = -1e30f, total = 0;
    for (uint8_t s = 0; s < vocab; s++) if (next[s] > best) best = next[s];
    for (uint8_t s = 0; s < vocab; s++) total += expf(next[s] - best);
    float shift = best + logf(total);
    for (uint8_t s = 0; s < vocab; s++) next[s] -= shift;
    for (uint8_t s = vocab; s < MS_SYMBOLS; s++) next[s] = -30.0f;
}

void ms_step(uint8_t symbol, float next[MS_SYMBOLS]) {
    if (!fast_mode && !is_q4_model) {
        ms_step_float_ref(symbol, next);
        return;
    }

    static qvec_t x, h, q, k, v, mixed, part, gate, up;
    static int32_t scores_q8[MS_CONTEXT];
    static uint16_t w_q15[MS_CONTEXT];
    static int32_t mixed_acc[MS_MAX_WIDTH];
    static float head_scale[8];
    static int32_t head_raw[MS_MAX_WIDTH];
    static int32_t logits[MS_SYMBOLS];
    uint8_t at = length++;

    // Embed symbol directly into int16 qvec (shift left 7 so [-128..127] -> [-16384..16256])
    const int8_t *emb = symbols.numbers + (uint32_t)symbol * width;
    for (uint8_t i = 0; i < width; i++) x.v[i] = (int16_t)((int32_t)emb[i] << 7);
    x.scale = symbols.step * (1.0f / 128.0f);

    for (uint8_t l = 0; l < layers; l++) {
        ms_core1_check_pause();
        const layer_t *layer = &stack[l];

        q_normalize(&layer->attention_norm, &x, &h);
        q_multiply(&layer->linear[Q], &h, &q, width, width);
        q_multiply(&layer->linear[K], &h, &k, width, width);
        q_multiply(&layer->linear[V], &h, &v, width, width);
        q_rotate(&q, at);
        q_rotate(&k, at);

        // Store int8 KV cache directly: k.v is in [-11585..11585], v.v is in [-16383..16383].
        // Quantizing by >> 7 maps [-16383..16383] -> [-127..127] with zero float per element!
        for (uint8_t i = 0; i < width; i++) {
            int32_t kv = (k.v[i] + (k.v[i] >= 0 ? 64 : -64)) >> 7;
            if (kv > 127) kv = 127; else if (kv < -127) kv = -127;
            keys[l][at][i] = (int8_t)kv;
            int32_t vv = (v.v[i] + (v.v[i] >= 0 ? 64 : -64)) >> 7;
            if (vv > 127) vv = 127; else if (vv < -127) vv = -127;
            values[l][at][i] = (int8_t)vv;
        }
        key_scale[l][at] = k.scale * 128.0f;
        value_scale[l][at] = v.scale * 128.0f;

        // Pure integer attention (int8 KV cache -> 32-bit int32 arithmetic, zero int64!)
        float q_shrink_256 = q.scale * shrink * 256.0f;
        static int32_t ks_q15[MS_CONTEXT];
        static uint16_t vs_q10[MS_CONTEXT];
        float vmax = 1e-12f;
        for (uint8_t t = 0; t <= at; t++) {
            // |q.v| <= 11585, |keys| <= 127 -> |dot| <= 12 * 11585 * 127 = 17.6M!
            // Shift dot right by 4 -> |dot>>4| <= 1.1M; multiply by ks_q15 (<= 1000) fits int32 easily!
            float f = key_scale[l][t] * q_shrink_256 * 16.0f * 1048576.0f;
            ks_q15[t] = (int32_t)(f + 0.5f);
            if (value_scale[l][t] > vmax) vmax = value_scale[l][t];
        }
        float vinv = 1023.0f / vmax;
        for (uint8_t t = 0; t <= at; t++) {
            vs_q10[t] = (uint16_t)(value_scale[l][t] * vinv + 0.5f);
        }

        float max_head_scale = 1e-12f;
        for (uint8_t head = 0; head < heads; head++) {
            uint8_t from = head * head_size;
            int32_t best_q8 = -0x3FFFFFFF;
            for (uint8_t t = 0; t <= at; t++) {
                int32_t dot = 0;
                const int8_t *kt = &keys[l][t][from];
                const int16_t *qv = &q.v[from];
                for (uint8_t i = 0; i < head_size; i++) dot += (int32_t)qv[i] * kt[i];
                int32_t sc_q8 = (int32_t)(((int64_t)(dot >> 4) * ks_q15[t]) >> 20);
                scores_q8[t] = sc_q8;
                if (sc_q8 > best_q8) best_q8 = sc_q8;
            }
            uint32_t total_q15 = 0;
            for (uint8_t t = 0; t <= at; t++) {
                uint16_t w = fast_exp_q8(best_q8 - scores_q8[t]);
                total_q15 += w;
                w_q15[t] = (uint16_t)(((uint32_t)w * (uint32_t)vs_q10[t] + 16384u) >> 15);
            }
            head_scale[head] = (vmax * (32768.0f / 1023.0f)) / (float)total_q15;
            if (head_scale[head] > max_head_scale) max_head_scale = head_scale[head];

            for (uint8_t i = 0; i < head_size; i++) {
                int32_t sum = 0;
                for (uint8_t t = 0; t <= at; t++) {
                    uint16_t wt = w_q15[t];
                    if (wt) sum += (int32_t)wt * values[l][t][from + i];
                }
                head_raw[from + i] = sum;
            }
        }
        // Unify all heads onto max_head_scale (head_raw <= 64 * 1023 * 127 = 8.3M -> * hs_q8 fits int32!)
        for (uint8_t head = 0; head < heads; head++) {
            uint8_t from = head * head_size;
            int32_t hs_q8 = (int32_t)((head_scale[head] / max_head_scale) * 256.0f + 0.5f);
            for (uint8_t i = 0; i < head_size; i++) {
                mixed_acc[from + i] = (head_raw[from + i] * hs_q8) >> 8;
            }
        }
        pack_i32_to_qvec(mixed_acc, width, max_head_scale, &mixed);

        q_multiply(&layer->linear[O], &mixed, &part, width, width);
        q_add(&x, &part, width);

        q_normalize(&layer->mlp_norm, &x, &h);
        q_multiply(&layer->linear[GATE], &h, &gate, width, hidden);
        q_multiply(&layer->linear[UP], &h, &up, width, hidden);
        q_silu_mul(&gate, &up, &gate, hidden);
        q_multiply(&layer->linear[DOWN], &gate, &part, hidden, width);
        q_add(&x, &part, width);
    }

    // Final norm + tied output projection (vocab symbols: 43 EN or 55 PT-BR)
    q_normalize(&final_norm, &x, &h);
    q_multiply_core(symbols.numbers, h.v, logits, width, vocab);
    int32_t best_i = -0x3FFFFFFF;
    for (uint8_t s = 0; s < vocab; s++) {
        if (logits[s] > best_i) best_i = logits[s];
    }
    float lscale = h.scale * symbols.step;
    int32_t lscale_q24 = (int32_t)(lscale * (256.0f * 16777216.0f) + 0.5f);
    uint32_t total_q15 = 0;
    for (uint8_t s = 0; s < vocab; s++) {
        int32_t diff_q8 = (int32_t)(((int64_t)(best_i - logits[s]) * lscale_q24) >> 24);
        total_q15 += fast_exp_q8(diff_q8);
    }
    float shift = (float)best_i * lscale + logf((float)total_q15 * (1.0f / 32767.0f));
    for (uint8_t s = 0; s < vocab; s++) {
        next[s] = (float)logits[s] * lscale - shift;
    }
    for (uint8_t s = vocab; s < MS_SYMBOLS; s++) next[s] = -30.0f;
}
