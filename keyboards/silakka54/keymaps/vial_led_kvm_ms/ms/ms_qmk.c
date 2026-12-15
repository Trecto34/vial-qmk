#include "ms_qmk.h"

#include <string.h>

#include "hardware/structs/timer.h"
#include "hardware/sync.h"
#include "pico/platform.h"

#include "gru_v4.h"
#include "keyboard.h"
#include "lang_auto.h"
#include "symbols.h"

extern const uint8_t ms_v4_model_data[];
extern const uint8_t ms_words_en_data[], ms_bigrams_en_data[], ms_bloom_en_data[];
extern const uint8_t ms_words_pt_data[], ms_bigrams_pt_data[], ms_bloom_pt_data[];

// Gaming-safe thresholds (no manual gaming mode/layer needed):
#define HELD_MS 320
#define CHORD_MS 200

// Safe KVM + Wayland/Electron HID replay pacing (non-blocking TX queue on Core 0):
#define KVM_KEY_HOLD_MS  5
#define KVM_KEY_GAP_MS   2
#define KVM_DEAD_HOLD_MS 7
#define KVM_DEAD_GAP_MS  4

#define MAX_HELD 8
#define MAX_TAIL_CHARS 24

// ---------------------------------------------------------------------------
// Core 1 lifecycle & RAM-resident flash-lockout (started by ChibiOS hal_lld!)
// ---------------------------------------------------------------------------
static volatile bool core1_alive = false;
static volatile bool core1_go = false;
static volatile bool core1_pause_req = false;
static volatile bool core1_paused = false;

static void __no_inline_not_in_flash_func(ms_core1_park_until_go)(void) {
    core1_alive = true;
    core1_paused = true;
    __dmb();
    while (!core1_go || core1_pause_req) {
        __asm__ volatile("nop");
    }
    core1_paused = false;
    __dmb();
}

void __no_inline_not_in_flash_func(ms_core1_check_pause)(void) {
    if (__builtin_expect(core1_pause_req, 0)) {
        core1_paused = true;
        __dmb();
        while (core1_pause_req) {
            __asm__ volatile("nop");
        }
        core1_paused = false;
        __dmb();
    }
}

void rp2040_flash_lockout_enter(void) {
    if (!core1_alive) return;
    core1_pause_req = true;
    __dmb();
    while (!core1_paused) {
        __dmb();
    }
}

void rp2040_flash_lockout_exit(void) {
    if (!core1_alive) return;
    core1_pause_req = false;
    __dmb();
    if (core1_go) {
        while (core1_paused) {
            __dmb();
        }
    }
}

// ---------------------------------------------------------------------------
// Lock-free SPSC queues between Core 0 (QMK USB/matrix) and Core 1 (v4 GRU)
// ---------------------------------------------------------------------------
typedef enum {
    EVT_CHAR = 1,
    EVT_BSPC,
    EVT_ENTER,
    EVT_OTHER,
    EVT_TOGG,
    EVT_SET_EN,
    EVT_SET_PT,
    EVT_SET_OFF,
    EVT_STAT,
    EVT_UNDO_FIX,
} ms_evt_kind_t;

typedef struct {
    uint8_t kind;
    char ch;
    uint32_t seq;
    uint32_t now;
} ms_evt_t;

#define EVT_Q_SIZE 64
#define EVT_Q_MASK (EVT_Q_SIZE - 1)
static ms_evt_t evt_q[EVT_Q_SIZE];
static volatile uint8_t evt_head = 0;  // written by Core 0
static volatile uint8_t evt_tail = 0;  // written by Core 1

typedef struct {
    uint8_t bspc;
    uint32_t fix_seq;
    char text[KB_MAX_TEXT + 1];
    char orig[KB_MAX_TEXT + 1];
} ms_fix_msg_t;

#define OUT_Q_SIZE 8
#define OUT_Q_MASK (OUT_Q_SIZE - 1)
static ms_fix_msg_t out_q[OUT_Q_SIZE];
static volatile uint8_t out_head = 0;  // written by Core 1
static volatile uint8_t out_tail = 0;  // written by Core 0

// 1-tap Backspace undo state on Core 0 + Core0->Core1 mailbox
#define UNDO_FIX_WINDOW_MS 3500u
static bool undo_valid = false;
static uint32_t undo_at = 0;
static uint8_t undo_bspc_len = 0;
static uint8_t undo_fixed_len = 0;
static char undo_orig_full[KB_MAX_TEXT + MAX_TAIL_CHARS + 2];
static char undo_orig_base[KB_MAX_TEXT + 1];
static char undo_mb_orig[KB_MAX_TEXT + 1];
static volatile uint8_t undo_mb_fixed_len = 0;

// Active profile state (0=AUTO, 1=EN, 2=PT-BR, 3=OFF) and current language (KB_LANG_EN / KB_LANG_PT)
typedef enum { PROF_AUTO = 0, PROF_EN = 1, PROF_PT = 2, PROF_OFF = 3 } ms_profile_t;
static volatile uint8_t active_profile = PROF_AUTO;
static volatile uint8_t active_lang_v = KB_LANG_EN;

// Benchmark result mailbox (Core 1 -> Core 0)
static volatile bool stat_ready = false;
static volatile uint32_t stat_fast_us = 0;
static volatile uint8_t stat_profile = PROF_AUTO;
static volatile uint8_t stat_lang = KB_LANG_EN;

// Core 0 recent keystroke history for retroactive fix splicing
typedef struct {
    uint32_t seq;
    char ch;
    bool is_char;
} seq_rec_t;

#define SEQ_RING_SIZE 64
#define SEQ_RING_MASK (SEQ_RING_SIZE - 1)
static seq_rec_t seq_ring[SEQ_RING_SIZE];
static uint32_t core0_seq = 0;

// Core 0 non-blocking HID replay TX queue (keeps 1000 Hz matrix scan alive during 5-7ms KVM replay!)
typedef struct {
    uint8_t kc;
    uint8_t shift;
    uint8_t hold_ms;
    uint8_t gap_ms;
} tx_op_t;

#define TX_OPS_SIZE 256
#define TX_OPS_MASK (TX_OPS_SIZE - 1)
static tx_op_t tx_ops[TX_OPS_SIZE];
static uint16_t tx_head = 0;
static uint16_t tx_tail = 0;

enum { TX_IDLE = 0, TX_DOWN = 1, TX_GAP = 2 };
static uint8_t tx_state = TX_IDLE;
static bool tx_active = false;
static uint32_t tx_at = 0;
static tx_op_t tx_cur;
static uint8_t tx_user_mods = 0;

#define TX_SWALLOWED_MAX 16
typedef struct {
    uint8_t row;
    uint8_t col;
    bool active;
} tx_swallow_t;
static tx_swallow_t tx_swallowed[TX_SWALLOWED_MAX];

// Core 0 held-key tracker (by physical matrix row/col so layer changes never stick)
typedef struct {
    uint8_t row;
    uint8_t col;
    uint32_t at;
    bool active;
} held_slot_t;

static held_slot_t held[MAX_HELD];
static uint8_t held_count = 0;
static uint32_t chord_started_at = 0;
static bool held_invalidated = false;

// ABNT2 dead-key tracker on Core 0
enum { DEAD_NONE = 0, DEAD_ACUTE, DEAD_GRAVE, DEAD_TILDE, DEAD_CIRC };
static uint8_t pending_dead = DEAD_NONE;

static inline uint32_t rp_millis(void) {
    return timer_hw->timerawl / 1000u;
}

static void push_evt(ms_evt_kind_t kind, char ch, uint32_t seq, uint32_t now) {
    uint8_t h = evt_head;
    uint8_t next_h = (uint8_t)((h + 1) & EVT_Q_MASK);
    if (next_h == evt_tail) return;
    evt_q[h].kind = (uint8_t)kind;
    evt_q[h].ch = ch;
    evt_q[h].seq = seq;
    evt_q[h].now = now;
    __dmb();
    evt_head = next_h;
}

static void record_seq(char ch, bool is_char) {
    core0_seq++;
    seq_rec_t *r = &seq_ring[core0_seq & SEQ_RING_MASK];
    r->seq = core0_seq;
    r->ch = ch;
    r->is_char = is_char;
}

// ---------------------------------------------------------------------------
// Core 1 worker (entry point called directly by ChibiOS hal_lld start_core1!)
// ---------------------------------------------------------------------------
static void core1_flush_outputs(uint32_t fix_seq) {
    kb_out_t out;
    uint8_t pending_bspc = 0;
    while (kb_output(&out)) {
        if (out.kind == KB_OUT_BACKSPACE) {
            pending_bspc = out.count;
        } else if (out.kind == KB_OUT_TEXT) {
            uint8_t h = out_head;
            uint8_t next_h = (uint8_t)((h + 1) & OUT_Q_MASK);
            if (next_h != out_tail) {
                out_q[h].bspc = pending_bspc;
                out_q[h].fix_seq = fix_seq;
                strncpy(out_q[h].text, out.text, KB_MAX_TEXT);
                out_q[h].text[KB_MAX_TEXT] = 0;
                strncpy(out_q[h].orig, out.orig, KB_MAX_TEXT);
                out_q[h].orig[KB_MAX_TEXT] = 0;
                __dmb();
                out_head = next_h;
            }
            pending_bspc = 0;
        }
    }
}

static bool should_hold_queue_for_fix(void) {
    uint8_t t = evt_tail;
    uint8_t h = evt_head;
    if (t == h) return false;
    uint8_t chars = 0;
    while (t != h) {
        if (evt_q[t].kind != EVT_CHAR) return false;
        chars++;
        if (chars > MAX_TAIL_CHARS) return false;
        t = (uint8_t)((t + 1) & EVT_Q_MASK);
    }
    return true;
}

static __attribute__((noinline)) bool core1_switch_profile(ms_profile_t prof) {
    lang_auto_reset();
    active_profile = (uint8_t)prof;
    __dmb();
    if (prof == PROF_OFF) {
        kb_set_mode(KB_OFF);
        return true;
    }
    kb_lang_t lang = (prof == PROF_PT) ? KB_LANG_PT : KB_LANG_EN;
    active_lang_v = (uint8_t)lang;
    __dmb();
    if (lang == KB_LANG_PT) {
        return kb_open_v4(ms_v4_model_data, ms_words_pt_data, ms_bigrams_pt_data, ms_bloom_pt_data, KB_LANG_PT);
    }
    return kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN);
}

static __attribute__((noinline)) void core1_run_stat(void) {
    kb_key_other(rp_millis());
    kb_out_t dummy;
    while (kb_output(&dummy)) {}

    gru_state_t st;
    gru_pred_t pr;
    gru_v4_reset_bos(&st);
    volatile float sink = 0.0f;

    uint32_t t0 = timer_hw->timerawl;
    for (uint16_t i = 0; i < 64; i++) {
        gru_v4_predict(&st, &pr);
        sink += gru_v4_score_id(&pr, (uint16_t)(16u + (i & 31u)));
        gru_v4_step_id(&st, (uint16_t)(16u + (i & 31u)), &st);
    }
    uint32_t fast_us = timer_hw->timerawl - t0;
    (void)sink;

    kb_new_line();

    stat_fast_us = fast_us;
    stat_profile = active_profile;
    stat_lang = active_lang_v;
    __dmb();
    stat_ready = true;
}

void ms_core1_entry(void) {
    __asm__ volatile("cpsid i" ::: "memory");
    ms_core1_park_until_go();

    lang_auto_init(ms_words_en_data, ms_words_pt_data);
    lang_auto_set_blooms(ms_bloom_en_data, ms_bloom_pt_data);
    bool ok = core1_switch_profile(PROF_AUTO);
    uint32_t active_fix_seq = 0;

    for (;;) {
        ms_core1_check_pause();
        if (!ok) continue;

        while (evt_tail != evt_head) {
            if (kb_fixing() && should_hold_queue_for_fix()) break;

            uint8_t t = evt_tail;
            ms_evt_t ev = evt_q[t];
            __dmb();
            evt_tail = (uint8_t)((t + 1) & EVT_Q_MASK);

            switch (ev.kind) {
                case EVT_CHAR:
                    if (active_profile == PROF_AUTO) {
                        kb_lang_t cur = (kb_lang_t)active_lang_v;
                        kb_lang_t want = lang_auto_on_char(ev.ch, ev.now, cur);
                        if (want != cur) {
                            const uint8_t *w = (want == KB_LANG_PT) ? ms_words_pt_data : ms_words_en_data;
                            const uint8_t *bg = (want == KB_LANG_PT) ? ms_bigrams_pt_data : ms_bigrams_en_data;
                            const uint8_t *bl = (want == KB_LANG_PT) ? ms_bloom_pt_data : ms_bloom_en_data;
                            if (kb_swap_lang_v4(w, bg, bl, want)) {
                                active_lang_v = (uint8_t)want;
                                __dmb();
                            }
                        }
                    }
                    active_fix_seq = ev.seq;
                    kb_key_char(ev.ch, ev.now);
                    break;
                case EVT_BSPC:
                    lang_auto_backspace();
                    kb_key_backspace(ev.now);
                    break;
                case EVT_ENTER:
                    lang_auto_reset();
                    active_fix_seq = ev.seq;
                    kb_key_enter(ev.now);
                    break;
                case EVT_OTHER:
                    lang_auto_reset();
                    kb_key_other(ev.now);
                    break;
                case EVT_TOGG: {
                    ms_profile_t next_p = (active_profile == PROF_AUTO) ? PROF_EN
                                        : (active_profile == PROF_EN)   ? PROF_PT
                                        : (active_profile == PROF_PT)   ? PROF_OFF
                                                                        : PROF_AUTO;
                    ok = core1_switch_profile(next_p);
                    break;
                }
                case EVT_SET_EN:
                    ok = core1_switch_profile(PROF_EN);
                    break;
                case EVT_SET_PT:
                    ok = core1_switch_profile(PROF_PT);
                    break;
                case EVT_SET_OFF:
                    ok = core1_switch_profile(PROF_OFF);
                    break;
                case EVT_STAT:
                    core1_run_stat();
                    break;
                case EVT_UNDO_FIX:
                    __dmb();
                    kb_undo_last_fix(undo_mb_orig, undo_mb_fixed_len);
                    break;
            }
            core1_flush_outputs(active_fix_seq);
            ms_core1_check_pause();
        }

        if (kb_enabled()) {
            kb_work(rp_millis());
            core1_flush_outputs(active_fix_seq);
        }
    }
}

// ---------------------------------------------------------------------------
// Core 0 QMK / ABNT2 dead-key, accent & non-blocking KVM TX engine
// ---------------------------------------------------------------------------
static bool is_modifier_kc(uint16_t kc) {
    return (kc >= KC_LEFT_CTRL && kc <= KC_RIGHT_GUI) || IS_QK_ONE_SHOT_MOD(kc);
}

static bool is_plain_mod_kc(uint16_t kc) {
    return (kc >= KC_LEFT_CTRL && kc <= KC_RIGHT_GUI);
}

static bool is_layer_kc(uint16_t kc) {
    return IS_QK_MOMENTARY(kc) || IS_QK_TO(kc) || IS_QK_TOGGLE_LAYER(kc) ||
           IS_QK_DEF_LAYER(kc) || IS_QK_ONE_SHOT_LAYER(kc) || IS_QK_LAYER_MOD(kc);
}

static uint8_t combine_dead(uint8_t dead, uint16_t kc, bool shift) {
    uint8_t base = 0;
    if (dead == DEAD_ACUTE) {
        switch (kc) {
            case KC_A: base = MS_CH_A_ACUTE; break;
            case KC_E: base = MS_CH_E_ACUTE; break;
            case KC_I: base = MS_CH_I_ACUTE; break;
            case KC_O: base = MS_CH_O_ACUTE; break;
            case KC_U: base = MS_CH_U_ACUTE; break;
        }
    } else if (dead == DEAD_GRAVE) {
        if (kc == KC_A) base = MS_CH_A_GRAVE;
    } else if (dead == DEAD_TILDE) {
        if (kc == KC_A) base = MS_CH_A_TILDE;
        else if (kc == KC_O) base = MS_CH_O_TILDE;
    } else if (dead == DEAD_CIRC) {
        if (kc == KC_A) base = MS_CH_A_CIRC;
        else if (kc == KC_E) base = MS_CH_E_CIRC;
        else if (kc == KC_O) base = MS_CH_O_CIRC;
    }
    if (!base) return 0;
    return shift ? (uint8_t)(base | MS_CH_UPPER_BIT) : base;
}

static uint8_t typed_char_abnt2(uint16_t keycode, bool shift) {
    switch (keycode) {
        case KC_A ... KC_Z: return (uint8_t)((shift ? 'A' : 'a') + (keycode - KC_A));
        case KC_1 ... KC_0: return (uint8_t)((shift ? "!@#$%^&*()" : "1234567890")[keycode - KC_1]);
        case KC_SPC: return ' ';
        case KC_MINS: return shift ? '_' : '-';
        case KC_EQL: return shift ? '+' : '=';
        case KC_SCLN: return shift ? (uint8_t)(MS_CH_C_CED | MS_CH_UPPER_BIT) : MS_CH_C_CED;  // ç / Ç
        case KC_RBRC: return shift ? '{' : '[';
        case KC_BSLS: return shift ? '}' : ']';
        case KC_NUBS: return shift ? '|' : '\\';
        case KC_SLSH: return shift ? ':' : ';';
        case KC_GRV: return shift ? '"' : '\'';
        case KC_COMM: return shift ? '<' : ',';
        case KC_DOT: return shift ? '>' : '.';
        case KC_INT1: return shift ? '?' : '/';
    }
    return 0;
}

static uint16_t tx_free_slots(void) {
    return (uint16_t)((tx_tail - tx_head - 1) & TX_OPS_MASK);
}

static void tx_push_op(uint8_t kc, bool shift, uint8_t hold_ms, uint8_t gap_ms) {
    uint16_t next_h = (uint16_t)((tx_head + 1) & TX_OPS_MASK);
    if (next_h == tx_tail) return;
    tx_ops[tx_head].kc = kc;
    tx_ops[tx_head].shift = shift ? 1 : 0;
    tx_ops[tx_head].hold_ms = hold_ms;
    tx_ops[tx_head].gap_ms = gap_ms;
    tx_head = next_h;
}

static void tx_push_abnt2_char(uint8_t c) {
    if (ms_is_accent_lower(c) || ms_is_accent_upper(c)) {
        bool upper = ms_is_accent_upper(c);
        uint8_t lo = upper ? (uint8_t)(c - MS_CH_UPPER_BIT) : c;
        switch (lo) {
            case MS_CH_C_CED:   tx_push_op(KC_SCLN, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_A_ACUTE: tx_push_op(KC_LBRC, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_A, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_E_ACUTE: tx_push_op(KC_LBRC, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_E, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_I_ACUTE: tx_push_op(KC_LBRC, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_I, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_O_ACUTE: tx_push_op(KC_LBRC, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_O, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_U_ACUTE: tx_push_op(KC_LBRC, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_U, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_A_GRAVE: tx_push_op(KC_LBRC, true,  KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_A, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_A_TILDE: tx_push_op(KC_QUOT, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_A, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_O_TILDE: tx_push_op(KC_QUOT, false, KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_O, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_A_CIRC:  tx_push_op(KC_QUOT, true,  KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_A, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_E_CIRC:  tx_push_op(KC_QUOT, true,  KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_E, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
            case MS_CH_O_CIRC:  tx_push_op(KC_QUOT, true,  KVM_DEAD_HOLD_MS, KVM_DEAD_GAP_MS); tx_push_op(KC_O, upper, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return;
        }
        return;
    }
    if (c >= 'a' && c <= 'z') { tx_push_op((uint8_t)(KC_A + (c - 'a')), false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return; }
    if (c >= 'A' && c <= 'Z') { tx_push_op((uint8_t)(KC_A + (c - 'A')), true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return; }
    if (c >= '1' && c <= '9') { tx_push_op((uint8_t)(KC_1 + (c - '1')), false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return; }
    if (c == '0') { tx_push_op(KC_0, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); return; }
    switch (c) {
        case ' ':  tx_push_op(KC_SPC,  false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '\n': tx_push_op(KC_ENT,  false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '-':  tx_push_op(KC_MINS, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '_':  tx_push_op(KC_MINS, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '=':  tx_push_op(KC_EQL,  false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '+':  tx_push_op(KC_EQL,  true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '[':  tx_push_op(KC_RBRC, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '{':  tx_push_op(KC_RBRC, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case ']':  tx_push_op(KC_BSLS, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '}':  tx_push_op(KC_BSLS, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '\\': tx_push_op(KC_NUBS, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '|':  tx_push_op(KC_NUBS, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case ';':  tx_push_op(KC_SLSH, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case ':':  tx_push_op(KC_SLSH, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '\'': tx_push_op(KC_GRV,  false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '"':  tx_push_op(KC_GRV,  true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case ',':  tx_push_op(KC_COMM, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '<':  tx_push_op(KC_COMM, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '.':  tx_push_op(KC_DOT,  false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '>':  tx_push_op(KC_DOT,  true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '/':  tx_push_op(KC_INT1, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '?':  tx_push_op(KC_INT1, true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '!':  tx_push_op(KC_1,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '@':  tx_push_op(KC_2,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '#':  tx_push_op(KC_3,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '$':  tx_push_op(KC_4,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '%':  tx_push_op(KC_5,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '&':  tx_push_op(KC_7,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '*':  tx_push_op(KC_8,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case '(':  tx_push_op(KC_9,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
        case ')':  tx_push_op(KC_0,    true,  KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS); break;
    }
}

static void tx_push_abnt2_text(const char *s) {
    for (; *s; s++) tx_push_abnt2_char((uint8_t)*s);
}

static void tx_begin_if_needed(void) {
    if (tx_active) return;
    tx_user_mods = get_mods();
    clear_mods();
    clear_weak_mods();
    send_keyboard_report();
    tx_active = true;
    tx_state = TX_IDLE;
}

static void tx_work(void) {
    if (!tx_active) return;

    if (tx_state == TX_DOWN) {
        if (timer_elapsed32(tx_at) < tx_cur.hold_ms) return;
        unregister_code(tx_cur.kc);
        if (tx_cur.shift) unregister_code(KC_LSFT);
        tx_at = timer_read32();
        tx_state = TX_GAP;
        return;
    }

    if (tx_state == TX_GAP) {
        if (timer_elapsed32(tx_at) < tx_cur.gap_ms) return;
        tx_state = TX_IDLE;
    }

    if (tx_tail != tx_head) {
        tx_cur = tx_ops[tx_tail];
        tx_tail = (uint16_t)((tx_tail + 1) & TX_OPS_MASK);
        if (tx_cur.shift) register_code(KC_LSFT);
        register_code(tx_cur.kc);
        tx_at = timer_read32();
        tx_state = TX_DOWN;
        return;
    }

    // Queue drained: restore physical modifiers cleanly
    tx_active = false;
    tx_state = TX_IDLE;
    set_mods(tx_user_mods);
    clear_weak_mods();
    send_keyboard_report();
}

static void tx_flush_sync(void) {
    while (tx_active) {
        tx_work();
        if (tx_active) wait_ms(1);
    }
}

static void tx_swallow_add(uint8_t row, uint8_t col) {
    for (uint8_t i = 0; i < TX_SWALLOWED_MAX; i++) {
        if (!tx_swallowed[i].active) {
            tx_swallowed[i].row = row;
            tx_swallowed[i].col = col;
            tx_swallowed[i].active = true;
            return;
        }
    }
}

static bool tx_swallow_remove(uint8_t row, uint8_t col) {
    for (uint8_t i = 0; i < TX_SWALLOWED_MAX; i++) {
        if (tx_swallowed[i].active && tx_swallowed[i].row == row && tx_swallowed[i].col == col) {
            tx_swallowed[i].active = false;
            return true;
        }
    }
    return false;
}

static void held_press(uint8_t row, uint8_t col, uint32_t now) {
    for (uint8_t i = 0; i < MAX_HELD; i++) {
        if (held[i].active && held[i].row == row && held[i].col == col) {
            held[i].at = now;
            return;
        }
    }
    for (uint8_t i = 0; i < MAX_HELD; i++) {
        if (!held[i].active) {
            held[i].row = row;
            held[i].col = col;
            held[i].at = now;
            held[i].active = true;
            held_count++;
            if (held_count == 2) chord_started_at = now;
            return;
        }
    }
}

static bool held_release(uint8_t row, uint8_t col) {
    for (uint8_t i = 0; i < MAX_HELD; i++) {
        if (held[i].active && held[i].row == row && held[i].col == col) {
            bool was_long = timer_elapsed32(held[i].at) > HELD_MS;
            held[i].active = false;
            if (held_count > 0) held_count--;
            if (held_count < 2) chord_started_at = 0;
            if (held_count == 0) held_invalidated = false;
            return was_long;
        }
    }
    return false;
}

static bool held_exceeded(void) {
    if (held_count >= 2 && timer_elapsed32(chord_started_at) > CHORD_MS) return true;
    for (uint8_t i = 0; i < MAX_HELD; i++) {
        if (held[i].active && timer_elapsed32(held[i].at) > HELD_MS) return true;
    }
    return false;
}

void ms_qmk_init(void) {
    if (!is_keyboard_master()) return;
    memset(held, 0, sizeof held);
    memset(seq_ring, 0, sizeof seq_ring);
    memset(tx_swallowed, 0, sizeof tx_swallowed);
    held_count = 0;
    core0_seq = 0;
    pending_dead = DEAD_NONE;
    tx_head = tx_tail = 0;
    tx_active = false;
    tx_state = TX_IDLE;
    core1_go = true;
    __dmb();
}

bool ms_qmk_key(uint16_t keycode, keyrecord_t *record,
                uint16_t kc_togg, uint16_t kc_stat,
                uint16_t kc_en, uint16_t kc_pt, uint16_t kc_off) {
    if (!is_keyboard_master() || !core1_go) return true;

    bool ours = (keycode == kc_togg || keycode == kc_stat ||
                 keycode == kc_en || keycode == kc_pt || keycode == kc_off);
    uint32_t now = timer_read32();

    if (!record->event.pressed) {
        bool was_long = held_release(record->event.key.row, record->event.key.col);
        if (was_long && active_profile != PROF_OFF) {
            pending_dead = DEAD_NONE;
            record_seq(0, false);
            push_evt(EVT_OTHER, 0, core0_seq, now);
        }
        if (tx_swallow_remove(record->event.key.row, record->event.key.col)) {
            return false;
        }
        if (tx_active && is_plain_mod_kc(keycode)) {
            tx_user_mods &= (uint8_t)~MOD_BIT(keycode);
            return false;
        }
        return !ours;
    }

    // While non-blocking KVM HID replay is in progress, splice incoming user keys cleanly onto the TX queue!
    if (tx_active) {
        if (is_plain_mod_kc(keycode)) {
            tx_user_mods |= MOD_BIT(keycode);
            return false;
        }
        uint16_t tkc = keycode;
        if (IS_QK_MOD_TAP(tkc) || IS_QK_LAYER_TAP(tkc)) {
            if (record->tap.count == 0) return true;
            tkc = tkc & 0xFF;
        }
        if (is_layer_kc(tkc)) return true;

        bool caps_on = host_keyboard_led_state().caps_lock;
#ifdef CAPS_WORD_ENABLE
        caps_on = caps_on || is_caps_word_on();
#endif
        bool shift = (tx_user_mods & MOD_MASK_SHIFT) != 0;
        bool other_mods = (tx_user_mods & ~MOD_MASK_SHIFT) != 0;

        if (!ours && !other_mods && !caps_on && pending_dead == DEAD_NONE && tx_free_slots() >= 4) {
            if (tkc == KC_ENT) {
                held_press(record->event.key.row, record->event.key.col, now);
                tx_swallow_add(record->event.key.row, record->event.key.col);
                tx_push_op(KC_ENT, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS);
                undo_valid = false;
                record_seq(0, false);
                push_evt(EVT_ENTER, 0, core0_seq, now);
                return false;
            }
            uint8_t c = typed_char_abnt2(tkc, shift);
            if (c) {
                held_press(record->event.key.row, record->event.key.col, now);
                tx_swallow_add(record->event.key.row, record->event.key.col);
                tx_push_abnt2_char(c);
                undo_valid = false;
                record_seq((char)c, true);
                push_evt(EVT_CHAR, (char)c, core0_seq, now);
                return false;
            }
        }
        // Non-char / Backspace / dead key / Ctrl shortcut / special key: finish replay cleanly first
        tx_flush_sync();
    }

    if (ours) {
        pending_dead = DEAD_NONE;
        record_seq(0, false);
        if (keycode == kc_togg) push_evt(EVT_TOGG, 0, core0_seq, now);
        else if (keycode == kc_en) push_evt(EVT_SET_EN, 0, core0_seq, now);
        else if (keycode == kc_pt) push_evt(EVT_SET_PT, 0, core0_seq, now);
        else if (keycode == kc_off) push_evt(EVT_SET_OFF, 0, core0_seq, now);
        else if (keycode == kc_stat) push_evt(EVT_STAT, 0, core0_seq, now);
        return false;
    }

    if (active_profile == PROF_OFF) return true;

    uint16_t kc = keycode;
    if (IS_QK_MOD_TAP(kc) || IS_QK_LAYER_TAP(kc)) {
        if (record->tap.count == 0) return true;
        kc = kc & 0xFF;
    }
    if (is_modifier_kc(kc) || is_layer_kc(kc)) return true;

    held_press(record->event.key.row, record->event.key.col, now);
    if (held_exceeded()) {
        if (!held_invalidated) {
            held_invalidated = true;
            pending_dead = DEAD_NONE;
            record_seq(0, false);
            push_evt(EVT_OTHER, 0, core0_seq, now);
        }
        return true;
    }

    uint8_t mods = get_mods() | get_weak_mods() | get_oneshot_mods();
    bool shift = (mods & MOD_MASK_SHIFT) != 0;
    bool caps_active = host_keyboard_led_state().caps_lock;
#ifdef CAPS_WORD_ENABLE
    caps_active = caps_active || is_caps_word_on();
#endif

    // Handle ABNT2 dead keys (´/` on KC_LBRC, ~/^ on KC_QUOT)
    if (!(mods & ~MOD_MASK_SHIFT) && !caps_active) {
        if (kc == KC_LBRC) {
            pending_dead = shift ? DEAD_GRAVE : DEAD_ACUTE;
            return true;
        }
        if (kc == KC_QUOT) {
            pending_dead = shift ? DEAD_CIRC : DEAD_TILDE;
            return true;
        }
    }

    if (pending_dead != DEAD_NONE) {
        uint8_t dead = pending_dead;
        pending_dead = DEAD_NONE;
        if (!(mods & ~MOD_MASK_SHIFT) && !caps_active) {
            uint8_t combined = combine_dead(dead, kc, shift);
            if (combined) {
                record_seq((char)combined, true);
                push_evt(EVT_CHAR, (char)combined, core0_seq, now);
                return true;
            }
        }
        // Uncombined dead key put unknown text on screen; forget line safely
        record_seq(0, false);
        push_evt(EVT_OTHER, 0, core0_seq, now);
        return true;
    }

    if (kc == KC_BSPC && !(mods & ~MOD_MASK_SHIFT) && !caps_active &&
        undo_valid && timer_elapsed32(undo_at) <= UNDO_FIX_WINDOW_MS) {
        undo_valid = false;
        pending_dead = DEAD_NONE;

        tx_begin_if_needed();
        for (uint8_t i = 0; i < undo_bspc_len; i++) tx_push_op(KC_BSPC, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS);
        tx_push_abnt2_text(undo_orig_full);
        tx_work();

        memcpy(undo_mb_orig, undo_orig_base, sizeof undo_mb_orig);
        undo_mb_fixed_len = undo_fixed_len;
        __dmb();
        record_seq(0, false);
        push_evt(EVT_UNDO_FIX, 0, core0_seq, now);
        return false;  // swallow this 1 Backspace; next Backspace deletes normally!
    }
    undo_valid = false;

    if (kc == KC_ENT) {
        record_seq(0, false);
        push_evt((mods & ~MOD_MASK_SHIFT) ? EVT_OTHER : EVT_ENTER, 0, core0_seq, now);
    } else if ((mods & ~MOD_MASK_SHIFT) == MOD_BIT(KC_RALT) && !caps_active && (kc == KC_W || kc == KC_Q)) {
        // ABNT2 compact-keyboard AltGr+W = '?', AltGr+Q = '/'
        char c = (kc == KC_W) ? '?' : '/';
        record_seq(c, true);
        push_evt(EVT_CHAR, c, core0_seq, now);
    } else if ((mods & ~MOD_MASK_SHIFT) || caps_active) {
        record_seq(0, false);
        push_evt(EVT_OTHER, 0, core0_seq, now);
    } else if (kc == KC_BSPC) {
        record_seq(0, false);
        push_evt(EVT_BSPC, 0, core0_seq, now);
    } else if (kc == KC_TAB) {
        record_seq(0, false);
        push_evt(EVT_OTHER, 0, core0_seq, now);
    } else {
        uint8_t c = typed_char_abnt2(kc, shift);
        if (c) {
            record_seq((char)c, true);
            push_evt(EVT_CHAR, (char)c, core0_seq, now);
        } else {
            record_seq(0, false);
            push_evt(EVT_OTHER, 0, core0_seq, now);
        }
    }
    return true;
}

static void emit_fix(const ms_fix_msg_t *msg) {
    if (pending_dead != DEAD_NONE) return;  // don't interfere mid dead-key composition
    uint32_t delta = core0_seq - msg->fix_seq;
    if (delta > MAX_TAIL_CHARS) return;

    char tail[MAX_TAIL_CHARS + 1];
    for (uint32_t i = 0; i < delta; i++) {
        uint32_t s = msg->fix_seq + 1 + i;
        const seq_rec_t *r = &seq_ring[s & SEQ_RING_MASK];
        if (r->seq != s || !r->is_char) return;
        tail[i] = r->ch;
    }
    tail[delta] = 0;

    tx_begin_if_needed();
    uint8_t total_bspc = (uint8_t)(msg->bspc + delta);
    for (uint8_t i = 0; i < total_bspc; i++) tx_push_op(KC_BSPC, false, KVM_KEY_HOLD_MS, KVM_KEY_GAP_MS);
    tx_push_abnt2_text(msg->text);
    if (delta > 0) tx_push_abnt2_text(tail);
    tx_work();

    // Arm 1-tap Backspace undo window so user can immediately revert + ignore this fix
    if (msg->orig[0] != 0) {
        uint8_t flen = (uint8_t)strlen(msg->text);
        uint8_t olen = (uint8_t)strlen(msg->orig);
        undo_valid = true;
        undo_at = timer_read32();
        undo_fixed_len = flen;
        undo_bspc_len = (uint8_t)(flen + delta);
        memcpy(undo_orig_base, msg->orig, olen + 1);
        memcpy(undo_orig_full, msg->orig, olen);
        if (delta > 0) memcpy(undo_orig_full + olen, tail, delta);
        undo_orig_full[olen + delta] = 0;
    }
}

void ms_qmk_work(void) {
    if (!is_keyboard_master() || !core1_go) return;

    tx_work();

    if (held_count > 0 && !held_invalidated && held_exceeded()) {
        held_invalidated = true;
        pending_dead = DEAD_NONE;
        record_seq(0, false);
        push_evt(EVT_OTHER, 0, core0_seq, timer_read32());
    }

    while (out_tail != out_head) {
        uint8_t t = out_tail;
        ms_fix_msg_t msg = out_q[t];
        __dmb();
        out_tail = (uint8_t)((t + 1) & OUT_Q_MASK);
        emit_fix(&msg);
    }

    if (stat_ready) {
        stat_ready = false;
        __dmb();

        const char *mode_str = (stat_profile == PROF_AUTO)
                                   ? (stat_lang == KB_LANG_PT ? "auto(pt-br)" : "auto(en)")
                                   : (stat_profile == PROF_PT)  ? "pt-br"
                                   : (stat_profile == PROF_EN)  ? "en"
                                                                : "off";
        uint32_t total_ms = stat_fast_us / 1000u;
        uint32_t per_w_x10 = (stat_fast_us + 3200u) / 6400u;  // tenths of ms per word
        char pw[8];
        pw[0] = (char)('0' + (per_w_x10 / 10u) % 10u);
        pw[1] = '.';
        pw[2] = (char)('0' + (per_w_x10 % 10u));
        pw[3] = 0;

        tx_begin_if_needed();
        tx_push_abnt2_text("makes-sense v4 GRU (core1 240MHz): 64w=");
        tx_push_abnt2_text(get_u16_str((uint16_t)total_ms, '0'));
        tx_push_abnt2_text("ms (");
        tx_push_abnt2_text(pw);
        tx_push_abnt2_text("ms/w) lang=");
        tx_push_abnt2_text(mode_str);
        tx_push_abnt2_text("\n");
        tx_work();
    }
}

bool ms_qmk_is_pt_active(void) {
    return active_profile != PROF_OFF && active_lang_v == KB_LANG_PT;
}
