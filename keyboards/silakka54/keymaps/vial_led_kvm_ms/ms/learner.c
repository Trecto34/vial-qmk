// v4.1 adaptive learner. See learner.h. Pure C, no QMK, ~17 KB SRAM.
#include "learner.h"

#include <string.h>

__attribute__((weak)) bool ms_learn_word_is_valid(const char *w, uint8_t len) { (void)w; (void)len; return false; }

// ---------------------------------------------------------------------------
// Personal caches
// ---------------------------------------------------------------------------
#define USER_DICT_SLOTS 256
#define BIGRAM_SLOTS 512
#define WORD_DCYCLE_MASK 0x3FFFu  // pseudo-LRU clock, 16-bit ticks

typedef struct {
    char w[MS_LEARN_MAX_WORD];
    uint8_t len;
    uint8_t freq;      // 1..255, decays on wrap
    uint16_t clock;    // higher = more recent
    uint8_t pad;
} user_word_t;

typedef struct {
    char prev[12], cur[12];
    uint8_t pl, cl;
    uint8_t freq;
    uint16_t clock;
} bigram_t;

static user_word_t user_dict[USER_DICT_SLOTS];
static bigram_t bigram_cache[BIGRAM_SLOTS];
static uint16_t lru_clock = 1;

static uint16_t hash_word(const char *w, uint8_t len) {
    uint16_t h = 0x9E37u;
    for (uint8_t i = 0; i < len; i++) { h ^= (uint8_t)w[i]; h = (uint16_t)(h * 0x6255u); }
    return h;
}

static uint16_t hash_bigram(const char *p, uint8_t pl, const char *c, uint8_t cl) {
    uint16_t h = 0x51EDu;
    for (uint8_t i = 0; i < pl; i++) { h ^= (uint8_t)p[i]; h = (uint16_t)(h * 0x6255u); }
    h ^= 0x1F;
    for (uint8_t i = 0; i < cl; i++) { h ^= (uint8_t)c[i]; h = (uint16_t)(h * 0x6255u); }
    return h;
}

static uint8_t eq_word(const user_word_t *e, const char *w, uint8_t len) {
    return e->len == len && memcmp(e->w, w, len) == 0;
}

static void user_dict_boost(const char *w, uint8_t len, uint8_t amount) {
    if (!len || len > MS_LEARN_MAX_WORD) return;
    uint16_t h = hash_word(w, len);
    uint16_t i = (uint16_t)(h & (USER_DICT_SLOTS - 1));
    for (uint8_t probe = 0; probe < 16; probe++) {
        user_word_t *e = &user_dict[(i + probe) & (USER_DICT_SLOTS - 1)];
        if (e->len == 0) { memcpy(e->w, w, len); e->len = len; e->freq = amount; e->clock = ++lru_clock; return; }
        if (eq_word(e, w, len)) {
            if (e->freq < 250) e->freq = (uint8_t)(e->freq + amount);
            e->clock = ++lru_clock;
            return;
        }
    }
    // LRU eviction
    uint16_t worst = 0xFFFF;
    user_word_t *slot = &user_dict[i];
    for (uint8_t probe = 0; probe < 16; probe++) {
        user_word_t *e = &user_dict[(i + probe) & (USER_DICT_SLOTS - 1)];
        if (e->clock < worst) { worst = e->clock; slot = e; }
    }
    memcpy(slot->w, w, len); slot->len = len; slot->freq = amount; slot->clock = ++lru_clock;
}

float ms_learn_word_bonus(const char *w, uint8_t len) {
    if (!len || len > MS_LEARN_MAX_WORD) return 0.0f;
    uint16_t h = hash_word(w, len);
    uint16_t i = (uint16_t)(h & (USER_DICT_SLOTS - 1));
    for (uint8_t probe = 0; probe < 16; probe++) {
        const user_word_t *e = &user_dict[(i + probe) & (USER_DICT_SLOTS - 1)];
        if (e->len == 0) return 0.0f;
        if (eq_word(e, w, len)) {
            // frequency decay only for OLD entries (clock wrapped far past them), not fresh ones
            if ((uint16_t)(lru_clock - e->clock) > WORD_DCYCLE_MASK) {
                user_word_t *m = (user_word_t *)e;
                if (m->freq > 1) m->freq = (uint8_t)(m->freq - 1);
                m->clock = ++lru_clock;
            }
            return 0.35f * (float)e->freq;  // up to ~ +2.8 nats for heavily-promoted words
        }
    }
    return 0.0f;
}

static void bigram_boost(const char *p, uint8_t pl, const char *c, uint8_t cl) {
    if (!pl || !cl || pl > 12 || cl > 12) return;
    uint16_t h = hash_bigram(p, pl, c, cl);
    uint16_t i = (uint16_t)(h & (BIGRAM_SLOTS - 1));
    for (uint8_t probe = 0; probe < 16; probe++) {
        bigram_t *e = &bigram_cache[(i + probe) & (BIGRAM_SLOTS - 1)];
        if (e->pl == 0) { memcpy(e->prev, p, pl); memcpy(e->cur, c, cl); e->pl = pl; e->cl = cl; e->freq = 1; e->clock = ++lru_clock; return; }
        if (e->pl == pl && e->cl == cl && memcmp(e->prev, p, pl) == 0 && memcmp(e->cur, c, cl) == 0) {
            if (e->freq < 250) e->freq++;
            e->clock = ++lru_clock;
            return;
        }
    }
    uint16_t worst = 0xFFFF;
    bigram_t *slot = &bigram_cache[i];
    for (uint8_t probe = 0; probe < 16; probe++) {
        bigram_t *e = &bigram_cache[(i + probe) & (BIGRAM_SLOTS - 1)];
        if (e->clock < worst) { worst = e->clock; slot = e; }
    }
    memcpy(slot->prev, p, pl); memcpy(slot->cur, c, cl);
    slot->pl = pl; slot->cl = cl; slot->freq = 1; slot->clock = ++lru_clock;
}

float ms_learn_bigram_bonus(const char *prev, uint8_t pl, const char *cur, uint8_t cl) {
    if (!pl || !cl || pl > 12 || cl > 12) return 0.0f;
    uint16_t h = hash_bigram(prev, pl, cur, cl);
    uint16_t i = (uint16_t)(h & (BIGRAM_SLOTS - 1));
    for (uint8_t probe = 0; probe < 16; probe++) {
        const bigram_t *e = &bigram_cache[(i + probe) & (BIGRAM_SLOTS - 1)];
        if (e->pl == 0) return 0.0f;
        if (e->pl == pl && e->cl == cl && memcmp(e->prev, prev, pl) == 0 && memcmp(e->cur, cur, cl) == 0)
            return 0.18f * (float)e->freq;  // up to ~ +1.4 nats
    }
    return 0.0f;
}

// ---------------------------------------------------------------------------
// Online motor adaptation
// ---------------------------------------------------------------------------
// Decayed key-pair transposition table (26x26 u8, ~1 KB): entry [a][b] is boosted when the
// user manually fixes an adjacent transposition of that pair on opposite hands.
static uint8_t transposition_tbl[26][26];
static uint8_t slip_ema[26];     // per-key spatial slip tendency (Q8 EMA of observed slips)
static uint8_t drop_ema[26];     // per-key double-tap/drop rate

static uint8_t key_of(uint8_t c) { return (c >= 'a' && c <= 'z') ? (uint8_t)(c - 'a') : 0xFF; }
static bool opposite_hand(uint8_t a, uint8_t b) {
    // Silakka54 split: left hand a-g/q-t/1-5, right hand h-;/y-p/6-0
    static const bool right[26] = {0,0,0,0,0,0,1,1,1,1,1,1,1,1,1,1,1,0,0,0,1,1,1,1,1,1};
    return right[a] != right[b];
}

void ms_learn_motor_transpose_boost(uint8_t a, uint8_t b) {
    if (a > 25 || b > 25) return;
    if (transposition_tbl[a][b] < 200) transposition_tbl[a][b] += 40;
    if (transposition_tbl[b][a] < 200) transposition_tbl[b][a] += 40;
}

float ms_learn_motor_bonus(const char *typed, uint8_t tl, const char *cand, uint8_t cl, uint32_t flight_ms) {
    if (tl != cl || tl < 3) return 0.0f;
    // Detect adjacent transposition between typed and cand
    uint8_t diff = 0, pos[2] = {0, 0};
    for (uint8_t i = 0; i < tl; i++) {
        if (typed[i] != cand[i]) { if (diff == 2) return 0.0f; pos[diff++] = i; }
    }
    if (diff != 2 || pos[1] != pos[0] + 1) return 0.0f;
    if (typed[pos[0]] != cand[pos[1]] || typed[pos[1]] != cand[pos[0]]) return 0.0f;
    uint8_t a = key_of((uint8_t)cand[pos[0]]), b = key_of((uint8_t)cand[pos[1]]);
    if (a > 25 || b > 25 || !opposite_hand(a, b)) return 0.0f;
    if (flight_ms > 40) return 0.0f;  // only boost fast opposite-hand rollover transpositions
    uint8_t w = transposition_tbl[a][b] > transposition_tbl[b][a] ? transposition_tbl[a][b] : transposition_tbl[b][a];
    return 0.02f * (float)w;  // up to +4.0 nats for heavily-learned pairs
}

// ---------------------------------------------------------------------------
// Adaptive confidence threshold (rolling 50-fix undo rate)
// ---------------------------------------------------------------------------
#define FIX_HIST 50
static uint8_t fix_hist[FIX_HIST];  // 1 = undone
static uint8_t fix_hist_n = 0, fix_hist_i = 0;

static void fix_hist_push(uint8_t undone) {
    fix_hist[fix_hist_i] = undone;
    fix_hist_i = (uint8_t)((fix_hist_i + 1) % FIX_HIST);
    if (fix_hist_n < FIX_HIST) fix_hist_n++;
}

float ms_learn_undo_rate(void) {
    if (!fix_hist_n) return 0.0f;
    uint8_t s = 0;
    for (uint8_t i = 0; i < fix_hist_n; i++) s += fix_hist[i];
    return (float)s / (float)fix_hist_n;
}

float ms_learn_fix_threshold(float base) {
    float r = ms_learn_undo_rate();
    // >=12% undos -> noticeably conservative; clean prose -> slightly relaxed
    float adj = base + (r - 0.04f) * 0.9f;
    if (adj < base - 0.06f) adj = base - 0.06f;  // clean prose relaxes a little
    if (adj > 0.93f) adj = 0.93f;                // never above 93% posterior requirement
    return adj;
}

// ---------------------------------------------------------------------------
// Backspace edit-intent classifier
// ---------------------------------------------------------------------------
#define DEL_BUF 64
#define RET_BUF 64

static char del_buf[DEL_BUF];  // deleted chars in backspace order (reverse of typing)
static uint8_t del_len = 0;
static uint32_t del_first_at = 0, del_last_at = 0;
static char ret_buf[RET_BUF];
static uint8_t ret_len = 0;
static uint32_t ret_first_at = 0, ret_last_at = 0;
static uint32_t last_char_at = 0;
static uint32_t last_flight_ms = 200;
static bool del_ended_sentence = false;  // deletion crossed Enter/sentence bounds

// last fix, for undo classification
static char last_fix_raw[MS_LEARN_MAX_WORD];
static uint8_t last_fix_raw_len = 0;
static char last_fix_fixed[MS_LEARN_MAX_WORD];
static uint8_t last_fix_fixed_len = 0;
static uint32_t last_fix_at = 0;
static bool last_fix_undone = false;

void ms_learn_reset(void) {
    memset(user_dict, 0, sizeof user_dict);
    memset(bigram_cache, 0, sizeof bigram_cache);
    memset(transposition_tbl, 0, sizeof transposition_tbl);
    memset(fix_hist, 0, sizeof fix_hist);
    fix_hist_n = fix_hist_i = 0;
    lru_clock = 1;
    ms_learn_char(0, 0);
    del_len = ret_len = 0;
    last_fix_raw_len = last_fix_fixed_len = 0;
}

void ms_learn_char(uint8_t c, uint32_t now) {
    if (c) {
        if (now && last_char_at) {
            uint32_t d = now - last_char_at;
            last_flight_ms = d < 1000 ? d : 1000;
        }
        last_char_at = now;
        if (del_len > 0 && ret_len < RET_BUF) {  // typing after deletion: retype capture
            if (ret_len == 0) ret_first_at = now;
            ret_buf[ret_len++] = (char)c;
            ret_last_at = now;
        }
    }
}

void ms_learn_delete(uint8_t c, uint32_t now) {
    if (del_len < DEL_BUF) {
        if (del_len == 0) { del_first_at = now; ret_len = 0; }
        del_buf[del_len++] = (char)c;
        del_last_at = now;
    }
}

static uint8_t count_words(const char *s, uint8_t n) {
    uint8_t w = 0;
    bool in = false;
    for (uint8_t i = 0; i < n; i++) {
        if (s[i] == ' ') in = false;
        else if (!in) { in = true; w++; }
    }
    return w;
}

static void reverse_span(char *s, uint8_t n) {  // del_buf is backspace order -> typing order
    for (uint8_t i = 0; i < n / 2; i++) { char t = s[i]; s[i] = s[n - 1 - i]; s[n - 1 - i] = t; }
}

static uint8_t min3_(uint8_t a, uint8_t b, uint8_t c) { return a < b ? (a < c ? a : c) : (b < c ? b : c); }

static uint8_t edits_between(const char *a, uint8_t al, const char *b, uint8_t bl) {
    // small capped edit distance (no transposition credit)
    if (al > 16 || bl > 16) return 9;
    uint8_t d[17][17];
    for (uint8_t i = 0; i <= al; i++) d[i][0] = i;
    for (uint8_t j = 0; j <= bl; j++) d[0][j] = j;
    for (uint8_t i = 1; i <= al; i++)
        for (uint8_t j = 1; j <= bl; j++)
            d[i][j] = min3_((uint8_t)(d[i-1][j] + 1), (uint8_t)(d[i][j-1] + 1),
                            (uint8_t)(d[i-1][j-1] + (a[i-1] == b[j-1] ? 0 : 1)));
    return d[al][bl];
}

// Classify the pending (D -> R) pair. Called at a word boundary (space/punct/enter).
void ms_learn_word_boundary(uint32_t now, const char *cur_word, uint8_t clen,
                            const char *prev_word, uint8_t plen) {
    if (del_len == 0 || ret_len == 0) { del_len = ret_len = 0; return; }

    char D[DEL_BUF]; uint8_t Dl = del_len;
    memcpy(D, del_buf, Dl); reverse_span(D, Dl);
    char R[RET_BUF]; uint8_t Rl = ret_len;
    memcpy(R, ret_buf, Rl);
    del_len = ret_len = 0;
    // Trim trailing word-boundary chars from the retype (the trigger itself is captured too)
    while (Rl > 0 && (R[Rl - 1] == ' ' || R[Rl - 1] == '.' || R[Rl - 1] == ',' ||
                      R[Rl - 1] == '!' || R[Rl - 1] == '?' || R[Rl - 1] == ';' || R[Rl - 1] == ':'))
        Rl--;

    uint32_t span_ms = ret_last_at - del_first_at;
    uint8_t d_words = count_words(D, Dl);

    // --- Class 1: autocorrect undo (retype the exact raw word the fix replaced) ---
    if (last_fix_raw_len > 0 && Rl == last_fix_raw_len && memcmp(R, last_fix_raw, Rl) == 0) {
        ms_learn_on_undo(last_fix_raw, last_fix_raw_len);  // user really wanted the raw word
        return;
    }

    // --- Class 4: phrase / mind change: ignore with zero updates ---
    if (del_ended_sentence || d_words > 2 || span_ms > 3000) return;
    uint8_t ed = edits_between(D, Dl, R, Rl);
    if (ed > 3 || (Dl > Rl ? Dl - Rl : Rl - Dl) > 3) return;  // low similarity: mind change

    // Split D into words: first deleted word and the (optional) remainder
    uint8_t d1_len = 0;
    while (d1_len < Dl && D[d1_len] != ' ') d1_len++;

    // --- Class 3: contextual / grammar fix: both valid, high overlap -> bigram boost ---
    bool d_valid = ms_learn_word_is_valid(D, d1_len);
    bool r_valid = ms_learn_word_is_valid(R, Rl);
    if (d_valid && r_valid && d1_len == Dl && ed >= 1) {
        if (prev_word && plen) bigram_boost(prev_word, plen, R, Rl);
        return;
    }

    // --- Class 2: manual typo fix -> motor learning ---
    if (!d_valid && r_valid && d1_len == Dl && ed >= 1 && ed <= 2) {
        // Extract the physical edit op: adjacent transposition?
        uint8_t diff = 0, pos[2] = {0, 0};
        for (uint8_t i = 0; i < Dl && diff < 3; i++) {
            if (D[i] != R[i]) { if (diff < 2) pos[diff] = i; diff++; }
        }
        if (diff == 2 && pos[1] == pos[0] + 1 &&
            D[pos[0]] == R[pos[1]] && D[pos[1]] == R[pos[0]]) {
            uint8_t a = key_of((uint8_t)R[pos[0]]), b = key_of((uint8_t)R[pos[1]]);
            if (a <= 25 && b <= 25) ms_learn_motor_transpose_boost(a, b);
        } else if (diff >= 1 && diff <= 2) {
            // neighbor slip / drop / double-tap: per-key EMAs
            for (uint8_t i = 0; i < Dl; i++) {
                uint8_t k = key_of((uint8_t)D[i]);
                if (k <= 25 && slip_ema[k] < 220) slip_ema[k] = (uint8_t)(slip_ema[k] + 8);
            }
            if (Dl > Rl) {  // dropped a char (had to add one): double-tap tendency on the missing key
                for (uint8_t i = Rl; i < Dl && i < 16; i++) {
                    uint8_t k = key_of((uint8_t)R[i < Rl ? i : Rl - 1]);
                    if (k <= 25 && drop_ema[k] < 220) drop_ema[k] = (uint8_t)(drop_ema[k] + 8);
                }
            }
        }
        return;
    }
}

void ms_learn_enter(void) { del_ended_sentence = false; del_len = ret_len = 0; }
void ms_learn_flush_pending(void) { del_len = ret_len = 0; }

void ms_learn_on_fix(const char *raw, uint8_t rlen, const char *fixed, uint8_t flen,
                     const char *prev, uint8_t plen, uint32_t now) {
    (void)prev; (void)plen;
    if (rlen && rlen <= MS_LEARN_MAX_WORD && flen && flen <= MS_LEARN_MAX_WORD) {
        memcpy(last_fix_raw, raw, rlen); last_fix_raw_len = rlen;
        memcpy(last_fix_fixed, fixed, flen); last_fix_fixed_len = flen;
        last_fix_at = now;
        last_fix_undone = false;
        fix_hist_push(0);  // accepted (so far; an undo will overwrite the newest entry)
    }
}

void ms_learn_on_undo(const char *raw, uint8_t rlen) {
    // overwrite the newest history entry with "undone"
    if (fix_hist_n > 0) {
        uint8_t newest = (uint8_t)((fix_hist_i + FIX_HIST - 1) % FIX_HIST);
        fix_hist[newest] = 1;
    }
    last_fix_undone = true;
    if (rlen && rlen <= MS_LEARN_MAX_WORD) {
        // boost raw in the user dictionary; 2-3 undos auto-promote it (freq >= 3 dominates keep scores)
        user_dict_boost(raw, rlen, 2);
    }
}

uint32_t ms_learn_flight_ms(void);  // for the engine: last inter-key flight time
uint32_t ms_learn_flight_ms(void) { return last_flight_ms; }

// ---------------------------------------------------------------------------
// Persistence: compact packed records (same format for snapshots and delta pages)
// ---------------------------------------------------------------------------
// Record layout (little-endian):
//   [0] u8 type  [1] u8 len  [2..] payload
// Types: 1 user-dict word (len, word...), 2 bigram (pl,cl,prev,cur), 3 motor pair (a,b),
//        4 undo-rate history (n, bytes...), 5 socd mode
static uint8_t socd_mode_v = 0;

void ms_learn_set_socd(uint8_t mode) { socd_mode_v = mode; }
uint8_t ms_learn_socd(void) { return socd_mode_v; }

static uint8_t *put_rec(uint8_t *p, uint8_t *end, uint8_t type, const uint8_t *payload, uint8_t plen) {
    if (p + 2 + plen > end) return p;
    *p++ = type; *p++ = plen;
    memcpy(p, payload, plen);
    return p + plen;
}

void ms_learn_snapshot(uint8_t *buf, uint16_t *len) {
    uint8_t *p = buf, *end = buf + MS_LEARN_REC_MAX;
    for (uint16_t i = 0; i < USER_DICT_SLOTS; i++) {
        const user_word_t *e = &user_dict[i];
        if (e->len == 0 || e->freq < 2) continue;  // only promoted entries persist
        uint8_t payload[18] = {e->len, e->freq};
        memcpy(payload + 2, e->w, e->len);
        p = put_rec(p, end, 1, payload, (uint8_t)(e->len + 2));
    }
    for (uint16_t i = 0; i < BIGRAM_SLOTS; i++) {
        const bigram_t *e = &bigram_cache[i];
        if (e->pl == 0 || e->freq < 2) continue;
        uint8_t payload[26];
        payload[0] = e->pl; payload[1] = e->cl; payload[2] = e->freq;
        memcpy(payload + 3, e->prev, e->pl);
        memcpy(payload + 3 + e->pl, e->cur, e->cl);
        p = put_rec(p, end, 2, payload, (uint8_t)(e->pl + e->cl + 3));
    }
    for (uint8_t a = 0; a < 26; a++)
        for (uint8_t b = 0; b < 26; b++)
            if (transposition_tbl[a][b] >= 40) {  // only learned pairs persist (a<b to halve records)
                if (a >= b) continue;
                uint8_t payload[3] = {a, b, transposition_tbl[a][b]};
                p = put_rec(p, end, 3, payload, 3);
            }
    if (fix_hist_n) {
        uint8_t payload[FIX_HIST + 2] = {fix_hist_n, fix_hist_i};
        memcpy(payload + 2, fix_hist, fix_hist_n);
        p = put_rec(p, end, 4, payload, (uint8_t)(fix_hist_n + 2));
    }
    if (socd_mode_v) { uint8_t payload[1] = {socd_mode_v}; p = put_rec(p, end, 5, payload, 1); }
    *len = (uint16_t)(p - buf);
}

void ms_learn_restore(const uint8_t *buf, uint16_t len) {
    const uint8_t *p = buf, *end = buf + len;
    while (p + 2 <= end) {
        uint8_t type = p[0], plen = p[1];
        const uint8_t *payload = p + 2;
        if (payload + plen > end) break;
        switch (type) {
            case 1:
                if (plen >= 2 && payload[0] <= MS_LEARN_MAX_WORD && plen >= payload[0] + 2)
                    user_dict_boost((const char *)payload + 2, payload[0], payload[1]);
                break;
            case 2:
                if (plen >= 3 && (uint16_t)payload[0] + payload[1] + 3 == plen) {
                    const char *pv = (const char *)payload + 3;
                    bigram_boost(pv, payload[0], pv + payload[0], payload[1]);
                    bigram_t *e = &bigram_cache[(hash_bigram(pv, payload[0], pv + payload[0], payload[1])) & (BIGRAM_SLOTS - 1)];
                    if (e->pl == payload[0] && memcmp(e->prev, pv, payload[0]) == 0) e->freq = payload[2];
                }
                break;
            case 3:
                if (plen == 3 && payload[0] < 26 && payload[1] < 26) {
                    transposition_tbl[payload[0]][payload[1]] = payload[2];
                    transposition_tbl[payload[1]][payload[0]] = payload[2];
                }
                break;
            case 4:
                if (plen >= 2 && payload[0] <= FIX_HIST && plen >= payload[0] + 2) {
                    memcpy(fix_hist, payload + 2, payload[0]);
                    fix_hist_n = payload[0];
                    fix_hist_i = payload[1] < FIX_HIST ? payload[1] : 0;
                }
                break;
            case 5:
                if (plen == 1) socd_mode_v = payload[0];
                break;
        }
        p = payload + plen;
    }
}
