#include "keyboard.h"

#include <math.h>
#include <string.h>

#include "gru_v4.h"
#ifdef V4_DEBUG
#include <stdio.h>
#endif

// --- v4.1 static tech/dev loanword no-accent list (~50 words, ~300 B Flash) ---
// PT mode never fixes or accents these verbatim (typed form matches; "panico" still -> "pânico").
static const char *const TECH_NO_ACCENT[] = {
    "panic", "cache", "stack", "heap", "shader", "branch", "commit", "proxy", "socket",
    "token", "flash", "quant", "kernel", "debug", "nmap", "ffuf", "burp", "sudo", "buffer",
    "string", "pointer", "struct", "class", "array", "hash", "index", "patch", "merge",
    "clone", "script", "server", "client", "packet", "router", "driver", "thread",
    "mutex", "syscall", "register", "vector", "sprite", "hitbox", "frame", "combo",
    "driver", "render", "pipeline", "swap", "ioctl", "mmap", "null",
    // v4.1.1: dev workflow + gaming slang loanwords that must stay verbatim in PT prose
    "boot", "reboot", "build", "deploy", "rebase", "squash", "push", "pull", "fetch",
    "staged", "ranked", "support", "gameplay", "scrim", "smurf", "clutch", "carry",
    "dodge", "gank", "poke", "lane", "teamfight", "hitless", "speedrun", "any%", "nerf",
    "buff", "loot", "respawn", "checkpoint", "boss", "inventory", "quest", "npc", "hud",
};
static bool tech_no_accent(const char *w, uint8_t len) {
    for (uint8_t i = 0; i < sizeof(TECH_NO_ACCENT) / sizeof(TECH_NO_ACCENT[0]); i++) {
        const char *t = TECH_NO_ACCENT[i];
        if (strlen(t) == len && memcmp(t, w, len) == 0) return true;
    }
    return false;
}
#include "symbols.h"
#include "words.h"

#include "lang_auto.h"
#include "learner.h"

#define LINE_BUF 256
#define OUTPUTS 6
#define SCAN_BLOCKS 32
#define OPTIONS (KB_MAX_CANDIDATES + 1)
#define MAX_TWO_EDIT 4
#define MAX_SCORE_CANDIDATES 4

// Deferred 5-word pipelined Viterbi lattice (beam width 3 -> ~2.9 KB SRAM total!)
#define LAT_MAX 5
#define LAT_BEAM 3

typedef struct {
    uint16_t start;                             // start offset in line[]
    uint8_t on_screen_len;
    char on_screen[KB_MAX_WORD + 1];            // exact text currently on screen
    char trigger;                               // ' ', '.', ',', '!', '?', ';', ':'
    bool is_real_word;                          // true => Do-No-Harm high margin for retroactive flip
    uint8_t cand_count;                         // 1..LAT_BEAM
    uint8_t cand_len[LAT_BEAM];
    uint8_t cand_rank[LAT_BEAM];
    char cand[LAT_BEAM][KB_MAX_WORD + 1];       // lowercased candidates; [0] = on_screen lower
    float motor_lp[LAT_BEAM];
    float beam_score[LAT_BEAM];
    uint8_t beam_back[LAT_BEAM];
    gru_state_t beam_state[LAT_BEAM];
} lat_slot_t;

static lat_slot_t lat[LAT_MAX];
static uint8_t lat_len = 0;
static gru_state_t lat_base_state;
// v4.1.1: accumulated beam-chain score of the base anchor. Beam scores stay absolute from BOS
// across window shifts, while keep_sc re-anchors at 0 from the (shifted) base state: without
// subtracting this, every retroactive commit gain after 5+ words was under-estimated by the
// pre-window chain (-17 nats in "ela nao so tem razao como e gentil") and valid accent flips
// (e->é, nos->nós, esta->está) never committed.
static float lat_base_score = 0.0f;
static bool lat_base_valid = false;

static char line[LINE_BUF];
static uint16_t line_length = 0;
static bool known = true;
static kb_mode_t mode = KB_FIX_ONLY;
static kb_lang_t active_lang = KB_LANG_EN;
static char trigger_char = ' ';

typedef enum { JOB_IDLE, JOB_SCAN } job_t;
static job_t job = JOB_IDLE;
static bool retro_pending = false;       // language flipped: re-fix the last committed word on the next char
static bool retro_pending_second = false;  // v4.1: also re-evaluate the slot before it
static bool syntax_locked = false;  // code/CLI syntax detected: freeze fixes until Enter
static bool hard_frozen = false;     // game layer / host GAME-SECRET mode: freeze until unfrozen
static uint32_t last_char_at_ms = 0;

static char typed[KB_MAX_WORD + 1], options[OPTIONS][KB_MAX_WORD + 1];
static uint8_t typed_length, option_length[OPTIONS], option_rank[OPTIONS], option_edits[OPTIONS], option_count;
static uint16_t word_start, scan_block, scan_end, accent_scan_block, accent_scan_end;
static uint16_t extra_span_start[3], extra_span_end[3];
static uint8_t extra_span_count, extra_span_idx;
static bool scanning_extra_first, two_edit_fix;

static char options2[MAX_TWO_EDIT][KB_MAX_WORD + 1];
static uint8_t option2_length[MAX_TWO_EDIT], option2_rank[MAX_TWO_EDIT], option2_edits[MAX_TWO_EDIT], option2_count;

// Session ignore-list (16 words undone via 1-tap Backspace)
#define MAX_IGNORED_WORDS 16
static char ignored_words[MAX_IGNORED_WORDS][KB_MAX_WORD + 1];
static uint8_t ignored_len[MAX_IGNORED_WORDS];
static uint8_t ignored_count = 0, ignored_next = 0;

// Self-learning personal typo memory (32 slots in RAM)
#define MAX_PERSONAL_TYPOS 32
typedef struct {
    uint8_t bad_len, good_len;
    char bad[16], good[16];
} personal_typo_t;
static personal_typo_t personal_typos[MAX_PERSONAL_TYPOS];
static uint8_t personal_count = 0, personal_next = 0;
static char last_unfixed[16];
static uint8_t last_unfixed_len = 0;
static uint16_t last_unfixed_start = 0;
static bool last_unfixed_erased = false;

// Output queue
static kb_out_t outputs[OUTPUTS];
static uint8_t output_head = 0, output_count = 0;

__attribute__((weak)) void kb_trace(const char *event, const char *detail, int32_t a, int32_t b) {
    (void)event, (void)detail, (void)a, (void)b;
}

static void emit_ex(kb_out_kind_t kind, uint8_t count, const char *out_text, const char *orig_text) {
    if (output_count == OUTPUTS) return;
    kb_out_t *out = &outputs[(output_head + output_count++) % OUTPUTS];
    out->kind = kind;
    out->count = count;
    if (out_text) {
        size_t l = strlen(out_text);
        if (l > KB_MAX_TEXT) l = KB_MAX_TEXT;
        memcpy(out->text, out_text, l);
        out->text[l] = 0;
    } else {
        out->text[0] = 0;
    }
    if (orig_text) {
        size_t l = strlen(orig_text);
        if (l > KB_MAX_TEXT) l = KB_MAX_TEXT;
        memcpy(out->orig, orig_text, l);
        out->orig[l] = 0;
    } else {
        out->orig[0] = 0;
    }
}

bool kb_output(kb_out_t *out) {
    if (!output_count) return false;
    *out = outputs[output_head];
    output_head = (output_head + 1) % OUTPUTS;
    output_count--;
    return true;
}

static bool is_fix_trigger(char c) {
    return c == ' ' || c == '.' || c == ',' || c == '!' || c == '?' || c == ';' || c == ':';
}

static uint16_t punct_tok_id(char c) {
    if (c == '.') return V4_TOK_PERIOD;
    if (c == '?') return V4_TOK_QMARK;
    if (c == '!') return V4_TOK_EXCL;
    if (c == ',') return V4_TOK_COMMA;
    return 0;
}

// --- Silakka54 physical key coordinates ---
typedef struct { uint8_t hand, col, row; } silakka_key_t;
// QWERTY until the firmware sends the live layout (kb_set_key_pos)
static silakka_key_t SILAKKA_KEYS[26] = {
    {0, 0, 1}, {0, 4, 2}, {0, 2, 2}, {0, 2, 1}, {0, 2, 0}, {0, 3, 1}, {0, 4, 1},
    {1, 0, 1}, {1, 2, 0}, {1, 1, 1}, {1, 2, 1}, {1, 3, 1}, {1, 1, 2}, {1, 0, 2},
    {1, 3, 0}, {1, 4, 0}, {0, 0, 0}, {0, 3, 0}, {0, 1, 1}, {0, 4, 0}, {1, 1, 0},
    {0, 3, 2}, {0, 1, 0}, {0, 1, 2}, {1, 0, 0}, {0, 0, 2},
};

void kb_set_key_pos(uint8_t letter, uint8_t hand, uint8_t col, uint8_t row) {
    if (letter >= 'a' && letter <= 'z') SILAKKA_KEYS[letter - 'a'] = (silakka_key_t){hand, col, row};
}

bool kb_opposite_hands(uint8_t a, uint8_t b) { return SILAKKA_KEYS[a - 'a'].hand != SILAKKA_KEYS[b - 'a'].hand; }

static uint8_t silakka_key_dist(uint8_t a, uint8_t b) {
    a = ms_strip_accent(a);
    b = ms_strip_accent(b);
    if (a == b) return 0;
    if (a < 'a' || a > 'z' || b < 'a' || b > 'z') return 4;
    silakka_key_t ka = SILAKKA_KEYS[a - 'a'];
    silakka_key_t kb = SILAKKA_KEYS[b - 'a'];
    if (ka.hand != kb.hand) return 4;
    int dc = (int)ka.col - (int)kb.col; if (dc < 0) dc = -dc;
    int dr = (int)ka.row - (int)kb.row; if (dr < 0) dr = -dr;
    int d = dc + dr;
    return (uint8_t)(d <= 1 ? 1 : d == 2 ? 2 : 3);
}

// --- Confusable tables (EN & PT-BR; NO "mas"->"mais"!) ---
#define KB_CONFUSABLE_MARGIN 5.5f  // v4.1.1: killed wrong left-context swaps ("we went"->"we want")
#define KB_ACCENT_WEIGHT -1.5f
#define KB_TWO_EDIT_WEIGHT -5.0f

static const char *const CONFUSABLE_EN[][5] = {
    {"tough", "though", "thought", "through", NULL},
    {"phase", "phrase", NULL, NULL, NULL},
    {"area", "are", NULL, NULL, NULL},
    {"form", "from", NULL, NULL, NULL},
    {"then", "than", NULL, NULL, NULL},
    {"their", "there", "they're", NULL, NULL},
    {"your", "you're", NULL, NULL, NULL},
    {"its", "it's", NULL, NULL, NULL},
    {"were", "where", "we're", NULL, NULL},
    {"whose", "who's", NULL, NULL, NULL},
    {"lose", "loose", NULL, NULL, NULL},
    {"affect", "effect", NULL, NULL, NULL},
    {"weather", "whether", NULL, NULL, NULL},
    {"quiet", "quite", NULL, NULL, NULL},
    {"to", "too", "two", NULL, NULL},
    {"know", "now", "no", NULL, NULL},
    {"by", "buy", NULL, NULL, NULL},
    {"here", "hear", NULL, NULL, NULL},
    {"want", "went", NULL, NULL, NULL},
};

static const char *const CONFUSABLE_PT[][5] = {
    {"porque", "por que", "por qu\x85", "porqu\x85", NULL},
    {"esta", "est\x80", NULL, NULL, NULL},
    {"a", "h\x80", "\x81", NULL, NULL},
    {"e", "\x84", NULL, NULL, NULL},
    {"nos", "n\x87s", NULL, NULL, NULL},
    {"da", "d\x80", NULL, NULL, NULL},
    {"por", "p\x88r", NULL, NULL, NULL},
    {"tem", "t\x85m", NULL, NULL, NULL},
    {"vem", "v\x85m", NULL, NULL, NULL},
    {"pode", "p\x88""de", NULL, NULL, NULL},
    {"de", "d\x85", NULL, NULL, NULL},
    {"se", "s\x85", NULL, NULL, NULL},
    {"mal", "mau", NULL, NULL, NULL},
    {"sera", "ser\x80", NULL, NULL, NULL},
    {"pais", "pa\x86s", NULL, NULL, NULL},
    {"ate", "at\x84", NULL, NULL, NULL},
    {"duvida", "d\x8avida", NULL, NULL, NULL},
    {"publico", "p\x8a""blico", NULL, NULL, NULL},
    {"numero", "n\x8amero", NULL, NULL, NULL},
    {"comeco", "come\x8bo", NULL, NULL, NULL},
    {"preco", "pre\x8bo", NULL, NULL, NULL},
    {"servico", "servi\x8bo", NULL, NULL, NULL},
    {"historia", "hist\x87ria", NULL, NULL, NULL},
    {"familia", "fam\x86lia", NULL, NULL, NULL},
    {"musica", "m\x8asica", NULL, NULL, NULL},
    {"inicio", "in\x86""cio", NULL, NULL, NULL},
    {"pratica", "pr\x80tica", NULL, NULL, NULL},
    {"critica", "cr\x86tica", NULL, NULL, NULL},
    {"politica", "pol\x86tica", NULL, NULL, NULL},
    {"tecnica", "t\x84""cnica", NULL, NULL, NULL},
    {"maquina", "m\x80quina", NULL, NULL, NULL},
    {"fabrica", "f\x80""brica", NULL, NULL, NULL},
    {"copia", "c\x87pia", NULL, NULL, NULL},
    {"so", "s\x87", NULL, NULL, NULL},          // so -> só ("ela so tem razao")
    {"la", "l\x80", NULL, NULL, NULL},          // la -> lá ("la fora")
    {"as", "\x81s", NULL, NULL, NULL},          // as -> às ("fecha as oito")
    {"avo", "av\x87", "av\x88", NULL, NULL},    // avo -> avó/avô
};
// v4.2 Step 1.2: closed-class subject-verb agreement micro-rules (strictly general EN
// grammar, const Flash / 0 SRAM). When the previous committed word is a pronoun or
// auxiliary and the typed word is its mis-agreeing form, prefer the agreeing form.
typedef struct { const char *left; const char *wrong; const char *right; } kb_agree_t;
static const kb_agree_t KB_AGREEMENT[] = {
    {"he", "dose", "does"}, {"she", "dose", "does"}, {"it", "dose", "does"},
    {"he", "hace", "has"}, {"she", "hace", "has"}, {"it", "hace", "has"},
    {"i", "hace", "have"}, {"we", "hace", "have"}, {"you", "hace", "have"}, {"they", "hace", "have"},
    {"i", "has", "have"}, {"we", "has", "have"}, {"you", "has", "have"}, {"they", "has", "have"},
    {"he", "have", "has"}, {"she", "have", "has"}, {"it", "have", "has"},
    {"has", "ben", "been"}, {"have", "ben", "been"}, {"had", "ben", "been"},
};

typedef struct { const char *low; const char *cap; } cap_entry_t;
static const cap_entry_t PROPER_EN[] = {
    {"i", "I"}, {"i'm", "I'm"}, {"i'll", "I'll"}, {"i've", "I've"}, {"i'd", "I'd"},
    {"english", "English"}, {"portuguese", "Portuguese"}, {"brazil", "Brazil"}, {"brazilian", "Brazilian"},
    {"spanish", "Spanish"}, {"french", "French"}, {"german", "German"}, {"japanese", "Japanese"},
    {"monday", "Monday"}, {"tuesday", "Tuesday"}, {"wednesday", "Wednesday"}, {"thursday", "Thursday"},
    {"friday", "Friday"}, {"saturday", "Saturday"}, {"sunday", "Sunday"},
    {"mondays", "Mondays"}, {"tuesdays", "Tuesdays"}, {"wednesdays", "Wednesdays"}, {"thursdays", "Thursdays"},
    {"fridays", "Fridays"}, {"saturdays", "Saturdays"}, {"sundays", "Sundays"},
    {"january", "January"}, {"february", "February"}, {"april", "April"}, {"june", "June"},
    {"july", "July"}, {"august", "August"}, {"september", "September"}, {"october", "October"},
    {"november", "November"}, {"december", "December"},
    {"github", "GitHub"}, {"youtube", "YouTube"}, {"macos", "macOS"},
};
static const cap_entry_t PROPER_PT[] = {
    {"brasil", "Brasil"}, {"portugal", "Portugal"},
    {"github", "GitHub"}, {"youtube", "YouTube"}, {"macos", "macOS"},
};

static bool proper_cap_lookup(const char *low, uint8_t len, char *out) {
    const cap_entry_t *tbl = (active_lang == KB_LANG_PT) ? PROPER_PT : PROPER_EN;
    uint8_t n = (uint8_t)(active_lang == KB_LANG_PT
                              ? (sizeof(PROPER_PT) / sizeof(PROPER_PT[0]))
                              : (sizeof(PROPER_EN) / sizeof(PROPER_EN[0])));
    for (uint8_t i = 0; i < n; i++) {
        if (strlen(tbl[i].low) == len && memcmp(tbl[i].low, low, len) == 0) {
            memcpy(out, tbl[i].cap, len);
            return true;
        }
    }
    return false;
}

static bool is_after_sentence_punct(uint16_t pos) {
    if (pos < 2 || pos > line_length) return false;
    int i = (int)pos - 1;
    if (line[i] != ' ') return false;
    while (i >= 0 && line[i] == ' ') i--;
    if (i < 1) return false;
    char p = line[i];
    if (p != '.' && p != '!' && p != '?') return false;
    return ms_is_letter((uint8_t)line[i - 1]);
}

static void recase_segment(char *seg, uint8_t seg_len, bool typed_upper0, bool all_caps, bool sentence_start) {
    if (seg_len == 0) return;
    if (all_caps) {
        for (uint8_t i = 0; i < seg_len; i++) seg[i] = (char)ms_toupper((uint8_t)seg[i]);
        return;
    }
    char low[KB_MAX_WORD + 1];
    for (uint8_t i = 0; i < seg_len; i++) low[i] = (char)ms_tolower((uint8_t)seg[i]);
    if (proper_cap_lookup(low, seg_len, seg)) return;
    if (typed_upper0 || sentence_start) seg[0] = (char)ms_toupper((uint8_t)seg[0]);
}

static void recase_word(char *out, uint8_t out_len, const char *orig, uint8_t orig_len, uint16_t start_pos) {
    bool all_caps = orig_len > 1;
    for (uint8_t i = 0; i < orig_len; i++) {
        if (orig[i] == ' ') continue;
        all_caps &= ms_is_upper((uint8_t)orig[i]);
    }
    bool sent0 = is_after_sentence_punct(start_pos);
    uint8_t sp = out_len;
    for (uint8_t i = 0; i < out_len; i++) {
        if (out[i] == ' ') { sp = i; break; }
    }
    if (sp < out_len) {
        bool u0 = orig_len > 0 && ms_is_upper((uint8_t)orig[0]);
        bool u1 = false;
        for (uint8_t i = 0; i + 1 < orig_len; i++) {
            if (orig[i] == ' ') { u1 = ms_is_upper((uint8_t)orig[i + 1]); break; }
        }
        recase_segment(out, sp, u0, all_caps, sent0);
        recase_segment(out + sp + 1, (uint8_t)(out_len - sp - 1), u1, all_caps, false);
        return;
    }
    recase_segment(out, out_len, orig_len > 0 && ms_is_upper((uint8_t)orig[0]), all_caps, sent0);
}

// --- Ignore list & self-learning ---
static void ignore_add(const char *w, uint8_t len) {
    if (len == 0 || len > KB_MAX_WORD) return;
    char low[KB_MAX_WORD + 1];
    for (uint8_t i = 0; i < len; i++) low[i] = (char)ms_tolower((uint8_t)w[i]);
    for (uint8_t i = 0; i < personal_count; i++) {
        if (personal_typos[i].bad_len == len && memcmp(personal_typos[i].bad, low, len) == 0) {
            personal_typos[i].bad_len = 0;
        }
    }
    for (uint8_t i = 0; i < ignored_count; i++) {
        if (ignored_len[i] == len && memcmp(ignored_words[i], low, len) == 0) return;
    }
    uint8_t slot = ignored_next;
    memcpy(ignored_words[slot], low, len);
    ignored_len[slot] = len;
    ignored_next = (uint8_t)((ignored_next + 1) % MAX_IGNORED_WORDS);
    if (ignored_count < MAX_IGNORED_WORDS) ignored_count++;
}

static bool is_ignored_word(const char *low, uint8_t len) {
    for (uint8_t i = 0; i < ignored_count; i++) {
        if (ignored_len[i] == len && memcmp(ignored_words[i], low, len) == 0) return true;
    }
    return false;
}

static void personal_learn(const char *bad, uint8_t bl, const char *good, uint8_t gl) {
    if (bl < 3 || bl > 15 || gl < 3 || gl > 15) return;
    if (bl == gl && memcmp(bad, good, bl) == 0) return;
    for (uint8_t i = 0; i < personal_count; i++) {
        if (personal_typos[i].bad_len == bl && memcmp(personal_typos[i].bad, bad, bl) == 0) {
            memcpy(personal_typos[i].good, good, gl);
            personal_typos[i].good_len = gl;
            return;
        }
    }
    uint8_t slot = personal_next;
    memcpy(personal_typos[slot].bad, bad, bl);
    personal_typos[slot].bad_len = bl;
    memcpy(personal_typos[slot].good, good, gl);
    personal_typos[slot].good_len = gl;
    personal_next = (uint8_t)((personal_next + 1) % MAX_PERSONAL_TYPOS);
    if (personal_count < MAX_PERSONAL_TYPOS) personal_count++;
}

static bool personal_lookup(const char *bad, uint8_t bl, char *out, uint8_t *out_len) {
    if (bl < 3 || bl > 15) return false;
    for (uint8_t i = 0; i < personal_count; i++) {
        if (personal_typos[i].bad_len == bl && memcmp(personal_typos[i].bad, bad, bl) == 0) {
            memcpy(out, personal_typos[i].good, personal_typos[i].good_len);
            *out_len = personal_typos[i].good_len;
            return true;
        }
    }
    return false;
}

// --- Edit distance helpers ---
// v4.1.1: true when cand == typed with exactly one character deleted (any position)
static bool is_deletion_of(const char *typed, uint8_t tl, const char *cand, uint8_t cl) {
    if (cl + 1 != tl) return false;
    for (uint8_t k = 0; k <= cl; k++) {
        if (memcmp(typed, cand, k) == 0 && memcmp(typed + k + 1, cand + k, (size_t)(cl - k)) == 0) {
            return true;
        }
    }
    return false;
}

static bool accent_only_match(const char *a, uint8_t al, const char *b, uint8_t bl) {
    if (al != bl) return false;
    bool diff = false;
    for (uint8_t i = 0; i < al; i++) {
        uint8_t ca = (uint8_t)a[i], cb = (uint8_t)b[i];
        if (ca != cb) diff = true;
        if (ms_strip_accent(ca) != ms_strip_accent(cb)) return false;
    }
    return diff;
}

// v4.1.1: an accent-only "fix" may only ADD accents (typed "voce" -> "você"). A candidate
// that strips an accent the user typed with a dead key ("às" -> "as", "há" typed as such)
// is a de-correction and must never be proposed.
static bool accent_add_only(const char *typed, uint8_t tl, const char *cand, uint8_t cl) {
    if (!accent_only_match(typed, tl, cand, cl)) return false;
    for (uint8_t i = 0; i < tl; i++) {
        uint8_t ct = (uint8_t)typed[i], cc = (uint8_t)cand[i];
        if ((ms_is_accent_lower(ct) || ms_is_accent_upper(ct)) &&
            !ms_is_accent_lower(cc) && !ms_is_accent_upper(cc)) {
            return false;  // candidate removes a typed accent
        }
    }
    return true;
}

// v4.1.1: grammar priors for PT short accent homographs. The 169K GRU's raw gains overlap
// between "não e hoje" (needs é) and "voce e eu" (keeps e), so a tiny high-precision rule
// based on the previous word separates them: "não/como/quem/isso + é" vs "eu/ele/ela + e".
static float pt_homograph_prior(const char *prev, uint8_t plen, const char *cand, uint8_t clen) {
    if (!prev || plen == 0 || plen > KB_MAX_WORD) return 0.0f;
    // é (single byte 0x84): boosted after negation/question/cleft openers, penalised after subject pronouns
    if (clen == 1 && (uint8_t)cand[0] == MS_CH_E_ACUTE) {
        if ((plen == 3 && (memcmp(prev, "nao", 3) == 0 || memcmp(prev, "n\x83o", 3) == 0)) ||
            (plen == 4 && (memcmp(prev, "como", 4) == 0 || memcmp(prev, "quem", 4) == 0 ||
                           memcmp(prev, "isso", 4) == 0 || memcmp(prev, "tudo", 4) == 0 ||
                           memcmp(prev, "onde", 4) == 0))) {
            return 1.5f;
        }
        if ((plen == 2 && memcmp(prev, "eu", 2) == 0) ||
            (plen == 3 && (memcmp(prev, "ele", 3) == 0 || memcmp(prev, "ela", 3) == 0 ||
                           memcmp(prev, "tu", 2) == 0)) ||
            (plen == 4 && (memcmp(prev, "eles", 4) == 0 || memcmp(prev, "elas", 4) == 0 ||
                           memcmp(prev, "voce", 4) == 0 || memcmp(prev, "voc\x85", 4) == 0)) ||
            (plen == 5 && memcmp(prev, "voces", 5) == 0)) {
            return -2.5f;
        }
        // é after possessives/pronouns: "o irmao dela e muito engracado"
        if ((plen == 4 && (memcmp(prev, "dela", 4) == 0 || memcmp(prev, "dele", 4) == 0))) {
            return 1.5f;
        }
    }
    // só (s + 0x87): "não só ... como ..." is a fixed construction
    if (clen == 2 && (uint8_t)cand[0] == 's' && (uint8_t)cand[1] == MS_CH_O_ACUTE &&
        plen == 3 && (memcmp(prev, "nao", 3) == 0 || memcmp(prev, "n\x83o", 3) == 0)) {
        return 1.5f;
    }
    return 0.0f;
}

static bool one_edit_stripped(const char *low, uint8_t n, const char *word, uint8_t length, bool strip) {
    uint8_t at = 0, shorter = n < length ? n : length;
    while (at < shorter) {
        uint8_t a = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
        uint8_t b = strip ? ms_strip_accent((uint8_t)word[at]) : (uint8_t)word[at];
        if (a != b) break;
        at++;
    }
    #define EQ_TAIL(offA, offB, len) ({ \
        bool _ok = true; \
        for (uint8_t _k = 0; _k < (len); _k++) { \
            uint8_t _a = strip ? ms_strip_accent((uint8_t)low[(offA) + _k]) : (uint8_t)low[(offA) + _k]; \
            uint8_t _b = strip ? ms_strip_accent((uint8_t)word[(offB) + _k]) : (uint8_t)word[(offB) + _k]; \
            if (_a != _b) { _ok = false; break; } \
        } \
        _ok; \
    })
    if (length == n) {
        if (at == n) return false;
        if (EQ_TAIL(at + 1, at + 1, n - at - 1)) return true;
        if (at + 1 < n) {
            uint8_t a0 = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
            uint8_t a1 = strip ? ms_strip_accent((uint8_t)low[at + 1]) : (uint8_t)low[at + 1];
            uint8_t b0 = strip ? ms_strip_accent((uint8_t)word[at]) : (uint8_t)word[at];
            uint8_t b1 = strip ? ms_strip_accent((uint8_t)word[at + 1]) : (uint8_t)word[at + 1];
            if (a0 == b1 && a1 == b0 && EQ_TAIL(at + 2, at + 2, n - at - 2)) return true;
        }
        return false;
    }
    if (length == n + 1) return EQ_TAIL(at, at + 1, n - at);
    if (length + 1 == n) return EQ_TAIL(at + 1, at, length - at);
    #undef EQ_TAIL
    return false;
}

static uint8_t dl_distance(const char *a, uint8_t al, const char *b, uint8_t bl, uint8_t max_k, bool strip) {
    if (al > bl + max_k || bl > al + max_k) return 99;
    uint8_t prev2[KB_MAX_WORD + 2], prev1[KB_MAX_WORD + 2], cur[KB_MAX_WORD + 2];
    for (uint8_t j = 0; j <= bl; j++) prev1[j] = j;
    for (uint8_t i = 1; i <= al; i++) {
        cur[0] = i;
        uint8_t row_min = i;
        uint8_t ai = strip ? ms_strip_accent((uint8_t)a[i - 1]) : (uint8_t)a[i - 1];
        uint8_t ai_prev = (i > 1) ? (strip ? ms_strip_accent((uint8_t)a[i - 2]) : (uint8_t)a[i - 2]) : 0;
        for (uint8_t j = 1; j <= bl; j++) {
            uint8_t bj = strip ? ms_strip_accent((uint8_t)b[j - 1]) : (uint8_t)b[j - 1];
            uint8_t cost = (ai == bj) ? 0 : 1;
            uint8_t v = (uint8_t)(prev1[j] + 1);
            if (cur[j - 1] + 1 < v) v = (uint8_t)(cur[j - 1] + 1);
            if (prev1[j - 1] + cost < v) v = (uint8_t)(prev1[j - 1] + cost);
            if (i > 1 && j > 1) {
                uint8_t bj_prev = strip ? ms_strip_accent((uint8_t)b[j - 2]) : (uint8_t)b[j - 2];
                if (ai == bj_prev && ai_prev == bj && prev2[j - 2] + 1 < v) v = (uint8_t)(prev2[j - 2] + 1);
            }
            cur[j] = v;
            if (v < row_min) row_min = v;
        }
        if (row_min > max_k) return 99;
        memcpy(prev2, prev1, bl + 1);
        memcpy(prev1, cur, bl + 1);
    }
    return prev1[bl] <= max_k ? prev1[bl] : 99;
}

static float slip_weight_of(const char *low, uint8_t t, const char *meant, uint8_t m, uint8_t edits) {
    if (edits == 0) return KB_ACCENT_WEIGHT;
    if (edits >= 2) {
        // v4.2 geometry-aware multi-edit cost: flat edit distance treats a deletion as cheaper
        // than an adjacent-key fat-finger, so 2-3-edit real words ("rrain"->"train",
        // "toima"->"otima") lose to 1-edit junk ("rain", "toma"). Each physically-cheap
        // edit in the diff (adjacent-key substitution) softens the flat penalty; far-key
        // edits keep it expensive.
        uint8_t cheap = 0;
        if (t == m) {
            bool strip2 = (active_lang == KB_LANG_PT);
            uint8_t shown = 0;
            for (uint8_t i = 0; i < t && shown < 3; i++) {
                uint8_t a = strip2 ? ms_strip_accent((uint8_t)low[i]) : (uint8_t)low[i];
                uint8_t b = strip2 ? ms_strip_accent((uint8_t)meant[i]) : (uint8_t)meant[i];
                if (a != b) {
                    shown++;
                    if (silakka_key_dist(a, b) <= 1) cheap++;
                }
            }
        }
        return ((t >= 8) ? -7.0f : KB_TWO_EDIT_WEIGHT) + (float)cheap * 0.8f;
    }
    bool strip = (active_lang == KB_LANG_PT);
    uint8_t at = 0, shorter = m < t ? m : t;
    while (at < shorter) {
        uint8_t ca = strip ? ms_strip_accent((uint8_t)meant[at]) : (uint8_t)meant[at];
        uint8_t cb = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
        if (ca != cb) break;
        at++;
    }
    if (t == m && at < m) {
        bool rest_eq = true;
        for (uint8_t k = at + 1; k < m; k++) {
            uint8_t ca = strip ? ms_strip_accent((uint8_t)meant[k]) : (uint8_t)meant[k];
            uint8_t cb = strip ? ms_strip_accent((uint8_t)low[k]) : (uint8_t)low[k];
            if (ca != cb) { rest_eq = false; break; }
        }
        if (rest_eq) {
            return KB_SLIP_WEIGHT[silakka_key_dist((uint8_t)meant[at], (uint8_t)low[at]) <= 1 ? KB_NEAR_KEY : KB_FAR_KEY];
        }
        if (at + 1 < m) {
            uint8_t a0 = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
            uint8_t a1 = strip ? ms_strip_accent((uint8_t)low[at + 1]) : (uint8_t)low[at + 1];
            uint8_t b0 = strip ? ms_strip_accent((uint8_t)meant[at]) : (uint8_t)meant[at];
            uint8_t b1 = strip ? ms_strip_accent((uint8_t)meant[at + 1]) : (uint8_t)meant[at + 1];
            if (a0 == b1 && a1 == b0) return KB_SLIP_WEIGHT[KB_SWAPPED];
        }
    }
    if (t + 1 == m) return KB_SLIP_WEIGHT[KB_MISSING];
    uint8_t extra = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
    if (at && extra == (strip ? ms_strip_accent((uint8_t)low[at - 1]) : (uint8_t)low[at - 1])) {
        return KB_SLIP_WEIGHT[KB_DOUBLED];
    }
    bool near = (at && silakka_key_dist((uint8_t)low[at - 1], extra) <= 1) ||
                (at + 1 < t && silakka_key_dist((uint8_t)low[at + 1], extra) <= 1);
    return KB_SLIP_WEIGHT[near ? KB_EXTRA_NEAR : KB_EXTRA_FAR];
}

// --- Line buffer & minimal-diff emission ---
static void lat_reset(void) {
    lat_len = 0;
    lat_base_score = 0.0f;
    if (gru_v4_ready()) {
        gru_v4_reset_bos(&lat_base_state);
        lat_base_valid = true;
    } else {
        lat_base_valid = false;
    }
}

static void forget(bool after_enter) {
    line_length = 0;
    job = JOB_IDLE;
    known = after_enter;
    last_unfixed_len = 0;
    last_unfixed_erased = false;
    lat_reset();
}

static void line_append(char c) {
    if (line_length >= LINE_BUF - 2) {
        // Slide line buffer cleanly by half and invalidate older lattice starts
        uint16_t drop = LINE_BUF / 2;
        while (drop < line_length && line[drop - 1] != ' ') drop++;
        if (drop >= line_length) {
            line_length = 0;
            lat_reset();
        } else {
            memmove(line, line + drop, line_length - drop);
            line_length = (uint16_t)(line_length - drop);
            // Adjust or drop lattice entries
            uint8_t keep = 0;
            for (uint8_t i = 0; i < lat_len; i++) {
                if (lat[i].start >= drop) {
                    lat[keep] = lat[i];
                    lat[keep].start = (uint16_t)(lat[keep].start - drop);
                    keep++;
                } else {
                    lat_base_state = lat[i].beam_state[0];
                }
            }
            lat_len = keep;
        }
    }
    line[line_length++] = c;
}

// Emit minimal-diff replacement over line[span_start .. line_length), updating line[] cleanly!
// When retro-fixing an earlier word mid-line, the emitted span must also retype all
// on-screen text AFTER the fixed word (the span replaces line[span_start..line_length]).
static char fix_tail[KB_MAX_TEXT + 1];
static uint8_t fix_tail_len = 0;

static void emit_span_diff(uint16_t span_start, const char *new_span, uint8_t new_len) {
    if (span_start > line_length) return;
    uint16_t old_len_16 = (uint16_t)(line_length - span_start);
    char span_buf[KB_MAX_TEXT + 1];
    if (fix_tail_len && (uint16_t)new_len + fix_tail_len <= KB_MAX_TEXT) {
        memcpy(span_buf, new_span, new_len);
        memcpy(span_buf + new_len, fix_tail, fix_tail_len);
        new_len = (uint8_t)(new_len + fix_tail_len);
        span_buf[new_len] = 0;
        new_span = span_buf;
    }
    fix_tail_len = 0;
    if (old_len_16 > KB_MAX_TEXT || new_len > KB_MAX_TEXT) return;
    uint8_t old_len = (uint8_t)old_len_16;
    char old_span[KB_MAX_TEXT + 1];
    memcpy(old_span, line + span_start, old_len);
    old_span[old_len] = 0;

    // Minimal-diff prefix skip: only backspace back to the FIRST character that actually changed!
    uint8_t pref = 0;
    while (pref < old_len && pref < new_len && old_span[pref] == new_span[pref]) pref++;
    if (pref == old_len && pref == new_len) return;  // identical!

    uint8_t bspc = (uint8_t)(old_len - pref);
    char diff_new[KB_MAX_TEXT + 1], diff_orig[KB_MAX_TEXT + 1];
    uint8_t dnl = (uint8_t)(new_len - pref);
    memcpy(diff_new, new_span + pref, dnl);
    diff_new[dnl] = 0;
    memcpy(diff_orig, old_span + pref, bspc);
    diff_orig[bspc] = 0;

    emit_ex(KB_OUT_BACKSPACE, bspc, NULL, NULL);
    emit_ex(KB_OUT_TEXT, 0, diff_new, diff_orig);

    line_length = span_start;
    for (uint8_t i = 0; i < new_len; i++) line_append(new_span[i]);
}

// --- Pipelined 5-Word Deferred Viterbi Lattice ---
static const gru_state_t *lat_prev_state(uint8_t idx) {
    if (lat_len == 0) return &lat_base_state;
    return &lat[lat_len - 1].beam_state[idx];
}

static uint8_t lat_best_beam_idx(void) {
    if (lat_len == 0) return 0;
    const lat_slot_t *last = &lat[lat_len - 1];
    uint8_t best = 0;
    for (uint8_t i = 1; i < last->cand_count; i++) {
        if (last->beam_score[i] > last->beam_score[best]) best = i;
    }
    return best;
}

#ifdef KB_PC_BIDIR
// v4.5 PC-ONLY ablation: second (backward) GRU scoring the lattice right-to-left.
// Never compiled into firmware -- the real v4.5 would run this on the Right RP2040
// over TRRS. Auto-opens the backward blob on first use.
#include "gru_v4_bwd.h"
extern const uint8_t ms_v4_model_bwd_data[];
static bool kb_bwd_ready = false, kb_bwd_tried = false;
static bool kb_bwd_open_once(void) {
    if (!kb_bwd_tried) { kb_bwd_tried = true; kb_bwd_ready = gru_bwd_open(ms_v4_model_bwd_data); }
    return kb_bwd_ready;
}
// Backward score of a full-window path: sum over slots of log P_bwd(w_i | w_{i+1..end}).
static float kb_bwd_path_score(uint8_t nslots, const uint8_t *cand_idx) {
    if (!kb_bwd_open_once()) return 0.0f;
    gru_bstate_t st;
    gru_bwd_reset_bos(&st);
    float tot = 0.0f;
    uint16_t pid = punct_tok_id(lat[nslots - 1].trigger);
    if (pid) {
        gru_bpred_t pp;
        gru_bwd_predict(&st, &pp);
        tot += gru_bwd_score_id(&pp, pid);
        gru_bstate_t ps;
        gru_bwd_step_id(&st, pid, &ps);
        st = ps;
    }
    for (int i = (int)nslots - 1; i >= 0; i--) {
        uint8_t ci = cand_idx[i];
        gru_bpred_t pr;
        gru_bwd_predict(&st, &pr);
        tot += gru_bwd_score(&pr, lat[i].cand[ci], lat[i].cand_len[ci], lat[i].cand_rank[ci]);
        gru_bstate_t ns;
        gru_bwd_step(&st, lat[i].cand[ci], lat[i].cand_len[ci], &ns);
        st = ns;
    }
    return tot;
}
#endif

static void lat_push_and_maybe_commit(uint16_t start, const char *on_scr, uint8_t on_scr_len,
                                      char trig, bool is_real,
                                      uint8_t ncand, char cands[][KB_MAX_WORD + 1],
                                      const uint8_t *clens, const uint8_t *cranks, const float *motors) {
    if (!gru_v4_ready() || !lat_base_valid) return;
    if (ncand == 0) return;
    if (ncand > LAT_BEAM) ncand = LAT_BEAM;

    // Make room if lattice is full (shift out oldest slot, keeping its best beam state as new base)
    if (lat_len == LAT_MAX) {
        uint8_t b0 = 0;
        for (uint8_t i = 1; i < lat[0].cand_count; i++) {
            if (lat[0].beam_score[i] > lat[0].beam_score[b0]) b0 = i;
        }
        lat_base_state = lat[0].beam_state[b0];
        lat_base_score = lat[0].beam_score[b0];
        memmove(&lat[0], &lat[1], (LAT_MAX - 1) * sizeof(lat_slot_t));
        lat_len--;
    }

    uint8_t prev_cnt = (lat_len == 0) ? 1 : lat[lat_len - 1].cand_count;
    gru_pred_t preds[LAT_BEAM];
    float prev_scores[LAT_BEAM];
    for (uint8_t p = 0; p < prev_cnt; p++) {
        gru_v4_predict(lat_prev_state(p), &preds[p]);
        prev_scores[p] = (lat_len == 0) ? 0.0f : lat[lat_len - 1].beam_score[p];
    }

    lat_slot_t *sl = &lat[lat_len];
    sl->start = start;
    sl->on_screen_len = on_scr_len;
    memcpy(sl->on_screen, on_scr, on_scr_len);
    sl->on_screen[on_scr_len] = 0;
    sl->trigger = trig;
    sl->is_real_word = is_real;
    sl->cand_count = ncand;

    uint16_t ptid = punct_tok_id(trig);
    for (uint8_t c = 0; c < ncand; c++) {
        sl->cand_len[c] = clens[c];
        sl->cand_rank[c] = cranks[c];
        memcpy(sl->cand[c], cands[c], clens[c]);
        sl->cand[c][clens[c]] = 0;
        sl->motor_lp[c] = motors[c];

        float best_sc = -1e30f;
        uint8_t best_p = 0;
        for (uint8_t p = 0; p < prev_cnt; p++) {
            float lp = gru_v4_score(&preds[p], cands[c], clens[c], cranks[c]);
            // v4.1.1: MKBG Flash bigram reinforcement ("não é" beats "não e" even when the
            // GRU's own state signal is weak): 0.05 ms hash lookups, max ~2 nats.
            if (lat_len > 0) {
                lp += (float)kb_bigram_score(lat[lat_len - 1].cand[p], lat[lat_len - 1].cand_len[p],
                                             cands[c], clens[c]) * (2.0f / 255.0f);
            }
            float sc = prev_scores[p] + lp + motors[c];
#ifdef V4_DEBUG
            fprintf(stderr, "   [beam] cand=%s p=%u prev=%.2f lp=%.2f mo=%.2f\n", cands[c], p, prev_scores[p], lp, motors[c]);
#endif
            if (sc > best_sc) {
                best_sc = sc;
                best_p = p;
            }
        }
        sl->beam_score[c] = best_sc;
        sl->beam_back[c] = best_p;
        gru_v4_step(lat_prev_state(best_p), cands[c], clens[c], &sl->beam_state[c]);
        if (ptid) {
            gru_pred_t pp;
            gru_v4_predict(&sl->beam_state[c], &pp);
            sl->beam_score[c] += gru_v4_score_id(&pp, ptid);
            gru_state_t st_p;
            gru_v4_step_id(&sl->beam_state[c], ptid, &st_p);
            sl->beam_state[c] = st_p;
        }
    }
#ifdef V4_DEBUG
    fprintf(stderr, "[lat-push] slot=%u w0=%s ncand=%u trig=%c", lat_len, cands[0], ncand, trig);
    for (uint8_t c = 1; c < ncand; c++) fprintf(stderr, " |%s(m%.1f,b%.1f)", cands[c], motors[c], sl->beam_score[c]);
    fprintf(stderr, "\n");
#endif
    lat_len++;

    // Check if any earlier slot (0..lat_len-2) had deferred alternatives that right-hand context just resolved!
    bool has_earlier_ambig = false;
    for (uint8_t i = 0; i + 1 < lat_len; i++) {
        if (lat[i].cand_count > 1) { has_earlier_ambig = true; break; }
    }
    if (has_earlier_ambig && lat_len >= 2) {
        // Compute exact score of keeping all [0] (currently on screen) path:
        // Since beam_back[0] might point to non-0, re-evaluate keep-all-0 cleanly when needed,
        // or compare best path ending at argmax vs beam_score[0] if all-0 chain is intact!
        uint8_t best_end = lat_best_beam_idx();
        uint8_t path[LAT_MAX];
        path[lat_len - 1] = best_end;
        for (int i = (int)lat_len - 2; i >= 0; i--) {
            path[i] = lat[i + 1].beam_back[path[i + 1]];
        }
        uint8_t first_diff = lat_len;
        for (uint8_t i = 0; i < lat_len; i++) {
            if (path[i] != 0) { first_diff = i; break; }
        }
        if (first_diff < lat_len) {
            // Compute exact score of keeping [0] across all slots from lat_base_state!
            float keep_sc = 0.0f;
            gru_state_t ks = lat_base_state;
            for (uint8_t i = 0; i < lat_len; i++) {
                gru_pred_t kp;
                gru_v4_predict(&ks, &kp);
                keep_sc += gru_v4_score(&kp, lat[i].cand[0], lat[i].cand_len[0], lat[i].cand_rank[0]) + lat[i].motor_lp[0];
                if (i > 0) {
                    keep_sc += (float)kb_bigram_score(lat[i - 1].cand[0], lat[i - 1].cand_len[0],
                                                      lat[i].cand[0], lat[i].cand_len[0]) * (2.0f / 255.0f);
                }
                gru_state_t next_ks;
                gru_v4_step(&ks, lat[i].cand[0], lat[i].cand_len[0], &next_ks);
                ks = next_ks;
                uint16_t pid = punct_tok_id(lat[i].trigger);
                if (pid) {
                    gru_v4_predict(&ks, &kp);
                    keep_sc += gru_v4_score_id(&kp, pid);
                    gru_v4_step_id(&ks, pid, &next_ks);
                    ks = next_ks;
                }
            }
            float gain = (lat[lat_len - 1].beam_score[best_end] - lat_base_score) - keep_sc;
#ifdef KB_PC_BIDIR
            // v4.5 PC ablation: add the backward-GRU delta between the two competing paths
            // (true right-hand context evidence) to the forward beam delta.
            if (kb_bwd_open_once()) {
                uint8_t keep_ci[LAT_MAX], best_ci[LAT_MAX];
                for (uint8_t i = 0; i < lat_len; i++) { keep_ci[i] = 0; best_ci[i] = path[i]; }
                gain += 0.5f * (kb_bwd_path_score(lat_len, best_ci) - kb_bwd_path_score(lat_len, keep_ci));
            }
#endif
            // v4.1.1: accent-only confusable pairs ("e"/"é", "nos"/"nós", "esta"/"está") are
            // near-deterministic grammar decisions with a strong GRU signal: commit at a lower
            // margin than arbitrary real-word swaps (tough/thought stays at the strict 4.0).
            bool acc_pair = true;
            for (uint8_t c = 1; c < lat[first_diff].cand_count; c++) {
                if (lat[first_diff].cand_len[c] != lat[first_diff].cand_len[0] ||
                    !accent_only_match(lat[first_diff].cand[0], lat[first_diff].cand_len[0],
                                       lat[first_diff].cand[c], lat[first_diff].cand_len[c])) {
                    acc_pair = false;
                    break;
                }
            }
            float req = lat[first_diff].is_real_word
                            ? (acc_pair ? (lat[first_diff].cand_len[0] <= 1 ? 3.2f : 2.6f) : 4.0f)
                            : 1.8f;
#ifdef V4_DEBUG
            fprintf(stderr, "[lat-check] first_diff=%u gain=%.2f req=%.2f acc=%d cand0=%s keep=%.2f beam=%.2f\n",
                    first_diff, gain, req, (int)acc_pair, lat[first_diff].cand[0], keep_sc,
                    lat[lat_len - 1].beam_score[best_end]);
#endif

            if (gain >= req) {
                char new_span[KB_MAX_TEXT + 2];
                uint8_t nlen = 0;
                bool fits = true;
                for (uint8_t i = first_diff; i < lat_len; i++) {
                    uint8_t ci = path[i];
                    char wbuf[KB_MAX_WORD + 1];
                    uint8_t wl = lat[i].cand_len[ci];
                    memcpy(wbuf, lat[i].cand[ci], wl);
                    recase_word(wbuf, wl, lat[i].on_screen, lat[i].on_screen_len, lat[i].start);
                    if (nlen + wl + 1 > KB_MAX_TEXT) { fits = false; break; }
                    memcpy(new_span + nlen, wbuf, wl);
                    nlen += wl;
                    new_span[nlen++] = lat[i].trigger;
                }
                if (fits && (line_length - lat[first_diff].start) <= KB_MAX_TEXT) {
                    new_span[nlen] = 0;
                    kb_trace("lat-fix", new_span, (int32_t)(gain * 100.0f), first_diff);
                    emit_span_diff(lat[first_diff].start, new_span, nlen);
                    // Collapse committed slots to their chosen winner so they won't re-fire
                    uint16_t cur_pos = lat[first_diff].start;
                    for (uint8_t i = first_diff; i < lat_len; i++) {
                        uint8_t ci = path[i];
                        uint8_t wl = lat[i].cand_len[ci];
                        char wbuf[KB_MAX_WORD + 1];
                        memcpy(wbuf, lat[i].cand[ci], wl);
                        recase_word(wbuf, wl, lat[i].on_screen, lat[i].on_screen_len, cur_pos);
                        lat[i].start = cur_pos;
                        lat[i].on_screen_len = wl;
                        memcpy(lat[i].on_screen, wbuf, wl);
                        lat[i].on_screen[wl] = 0;
                        if (ci != 0) {
                            memcpy(lat[i].cand[0], lat[i].cand[ci], wl);
                            lat[i].cand[0][wl] = 0;
                            lat[i].cand_len[0] = wl;
                            lat[i].cand_rank[0] = lat[i].cand_rank[ci];
                            lat[i].beam_score[0] = lat[i].beam_score[ci];
                            lat[i].beam_state[0] = lat[i].beam_state[ci];
                        }
                        lat[i].cand_count = 1;
                        lat[i].motor_lp[0] = 0.0f;
                        cur_pos = (uint16_t)(cur_pos + wl + 1);
                    }
                }
            }
        }
    }

    // Sentence boundary (. ! ?): reset lattice cleanly for the next sentence!
    if (trig == '.' || trig == '!' || trig == '?') {
        lat_reset();
    }
}

// Helper: push a single deterministic (resolved) word into the lattice
static void lat_push_single(uint16_t start, const char *on_scr, uint8_t len, const char *low, uint8_t rank, char trig) {
    char c[1][KB_MAX_WORD + 1];
    memcpy(c[0], low, len);
    c[0][len] = 0;
    uint8_t cl[1] = {len}, cr[1] = {rank};
    float mo[1] = {0.0f};
    lat_push_and_maybe_commit(start, on_scr, len, trig, true, 1, c, cl, cr, mo);
}

// --- Confusables & PT-BR 4 porquês ---
static bool prev_is_pt_det(uint16_t pos) {
    if (pos < 2 || line[pos - 1] != ' ') return false;
    uint16_t end = (uint16_t)(pos - 1), s = end;
    while (s > 0 && line[s - 1] != ' ') s--;
    uint16_t len = (uint16_t)(end - s);
    char low[16];
    if (len == 0 || len >= sizeof(low)) return false;
    for (uint8_t i = 0; i < len; i++) low[i] = (char)ms_tolower((uint8_t)line[s + i]);
    static const char *const DETS[] = {"o", "um", "esse", "este", "aquele", "meu", "seu", "do", "no", "pelo"};
    for (uint8_t i = 0; i < sizeof(DETS) / sizeof(DETS[0]); i++) {
        if (strlen(DETS[i]) == len && memcmp(low, DETS[i], len) == 0) return true;
    }
    return false;
}

static bool handle_pt_pq(void) {
    if (active_lang != KB_LANG_PT) return false;
    if (!(typed_length == 2 && options[0][0] == 'p' && options[0][1] == 'q')) return false;

    char chosen[KB_MAX_WORD + 1];
    uint8_t clen = 0;
    char alt[KB_MAX_WORD + 1];
    uint8_t alen = 0;

    if (prev_is_pt_det(word_start)) {
        static const char PQ_N[] = "porqu\x85";
        clen = (uint8_t)strlen(PQ_N);
        memcpy(chosen, PQ_N, clen);
    } else if (trigger_char != ' ') {
        static const char PQ_E[] = "por qu\x85";
        clen = (uint8_t)strlen(PQ_E);
        memcpy(chosen, PQ_E, clen);
    } else {
        // Mid-sentence "pq ": score "por que" vs "porque" immediately with v4 GRU AND keep runner-up in lattice!
        const char *c0 = "por que", *c1 = "porque";
        float s0 = 0.0f, s1 = -1.0f;
        if (gru_v4_ready() && lat_base_valid) {
            gru_pred_t pr;
            gru_v4_predict(lat_prev_state(lat_best_beam_idx()), &pr);
            s0 = gru_v4_score(&pr, c0, 7, 220);
            s1 = gru_v4_score(&pr, c1, 6, 220);
        }
        if (s1 > s0) {
            clen = 6; memcpy(chosen, c1, clen);
            alen = 7; memcpy(alt, c0, alen);
        } else {
            clen = 7; memcpy(chosen, c0, clen);
            alen = 6; memcpy(alt, c1, alen);
        }
    }

    char fixed[KB_MAX_TEXT + 1];
    memcpy(fixed, chosen, clen);
    recase_word(fixed, clen, typed, typed_length, word_start);
    fixed[clen] = trigger_char;
    fixed[clen + 1] = 0;
    kb_trace("pq-fix", fixed, clen, 0);
    emit_span_diff(word_start, fixed, (uint8_t)(clen + 1));

    if (alen > 0) {
        char cands[2][KB_MAX_WORD + 1];
        memcpy(cands[0], chosen, clen); cands[0][clen] = 0;
        memcpy(cands[1], alt, alen);    cands[1][alen] = 0;
        uint8_t cl[2] = {clen, alen}, cr[2] = {220, 220};
        float mo[2] = {0.0f, -0.5f};  // gentle bias to keep immediate pick unless right context strongly flips it!
        lat_push_and_maybe_commit(word_start, fixed, clen, trigger_char, false, 2, cands, cl, cr, mo);
    } else {
        lat_push_single(word_start, fixed, clen, chosen, 220, trigger_char);
    }
    return true;
}

static bool load_confusables(void) {
    const char *const (*groups)[5] = (active_lang == KB_LANG_PT) ? CONFUSABLE_PT : CONFUSABLE_EN;
    uint8_t n_groups = (uint8_t)(active_lang == KB_LANG_PT
                                     ? (sizeof(CONFUSABLE_PT) / sizeof(CONFUSABLE_PT[0]))
                                     : (sizeof(CONFUSABLE_EN) / sizeof(CONFUSABLE_EN[0])));
    for (uint8_t g = 0; g < n_groups; g++) {
        bool match = false;
        for (uint8_t j = 0; j < 5 && groups[g][j]; j++) {
            const char *w = groups[g][j];
            if (strlen(w) == typed_length && memcmp(w, options[0], typed_length) == 0) { match = true; break; }
        }
        if (!match) continue;
        option_count = 1;
        option_rank[0] = kb_words_rank(options[0], typed_length);
        for (uint8_t j = 0; j < 5 && groups[g][j]; j++) {
            const char *w = groups[g][j];
            uint8_t wl = (uint8_t)strlen(w);
            if (wl == typed_length && memcmp(w, options[0], typed_length) == 0) continue;
            if (option_count < OPTIONS && wl <= KB_MAX_WORD) {
                memcpy(options[option_count], w, wl);
                option_length[option_count] = wl;
                option_rank[option_count] = kb_words_rank(w, wl);
                option_count++;
            }
        }
        return option_count > 1;
    }
    return false;
}

// --- Space-shift & merge fixer (2-token span evaluation via v4 GRU in ~2 ms!) ---
static bool find_prev_word(uint16_t from, uint16_t *pstart, uint8_t *plen, char *pbuf, char *plow) {
    if (from < 2 || line[from - 1] != ' ') return false;
    uint16_t pend = (uint16_t)(from - 1), ps = pend;
    while (ps > 0 && !is_fix_trigger(line[ps - 1])) ps--;
    uint16_t len = (uint16_t)(pend - ps);
    if (len == 0 || len > KB_MAX_WORD) return false;
    for (uint8_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)line[ps + i];
        if (!ms_is_letter(c)) return false;
        pbuf[i] = (char)c;
        plow[i] = (char)ms_tolower(c);
    }
    *pstart = ps;
    *plen = (uint8_t)len;
    return true;
}

static bool try_space_shift(uint16_t from, bool cur_in_dict) {
    uint16_t pstart;
    uint8_t plen;
    char pbuf[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
    if (!find_prev_word(from, &pstart, &plen, pbuf, plow)) return false;
    uint8_t total = (uint8_t)(plen + 1 + typed_length);
    if (total > KB_MAX_WORD) return false;

    bool prev_in_dict = kb_words_has(plow, plen);
    // v4.1.1: two VALID words must never merge ("trocar a senha" -> "trocara" was real PT!).
    // Merges are for two broken halves ("als o", "finishe d") or the "a rea" -> "area" shape
    // (valid prev + invalid cur).
    if (prev_in_dict && cur_in_dict) return false;

    // Candidate 1-word or 2-word spans
    typedef struct {
        bool is_pair;
        bool w2_edit1;  // second word needed a 1-edit fix (small score penalty: needs stronger GRU gain)
        char w1[KB_MAX_WORD + 1], w2[KB_MAX_WORD + 1];
        uint8_t l1, l2;
    } sp_cand_t;
    sp_cand_t cands[5];
    memset(cands, 0, sizeof cands);
    uint8_t ncand = 0;
    char tmp[KB_MAX_WORD + 2];

    // v4.1.1: if the current word has an ADD-ONLY accent fix pending ("otimo" -> "ótimo"),
    // a space-shift pair ("pão","tipo") is almost never the truth: skip pair candidates.
    bool cur_accent_fix = false;
    {
        char fw2[KB_MAX_WORD + 1]; uint8_t fwl2 = 0;
        if (!cur_in_dict && kb_words_find_edit1(options[0], typed_length, fw2, &fwl2) &&
            accent_add_only(options[0], typed_length, fw2, fwl2)) {
            cur_accent_fix = true;
        }
    }

    // 1) Merge: prev + cur ("als o" -> "also", "finishe d" -> "finished", "a rea" -> "area" + "are"!)
    uint8_t mlen = (uint8_t)(plen + typed_length);
    if (mlen <= KB_MAX_WORD) {
        memcpy(tmp, plow, plen);
        memcpy(tmp + plen, options[0], typed_length);
        if (kb_words_has(tmp, mlen) && ncand < 5) {
            cands[ncand].is_pair = false;
            memcpy(cands[ncand].w1, tmp, mlen); cands[ncand].l1 = mlen;
            ncand++;
            if (active_lang == KB_LANG_EN && mlen == 4 && memcmp(tmp, "area", 4) == 0 && ncand < 5) {
                cands[ncand].is_pair = false;
                memcpy(cands[ncand].w1, "are", 3); cands[ncand].l1 = 3;
                ncand++;
            }
        }
    }
    // 2) Shift space RIGHT: (prev + cur[0]) + " " + cur[1:]  (tail may need a 1-edit fix:
    //    "reall ygreate" -> "really" + "greate"->"great", "me uamig" -> "meu" + "amig"->"amigo")
    if (typed_length >= 2 && plen + 1 <= KB_MAX_WORD && !cur_accent_fix) {
        memcpy(tmp, plow, plen); tmp[plen] = options[0][0];
        if (kb_words_has(tmp, (uint8_t)(plen + 1)) && ncand < 5) {
            bool w2_ok = kb_words_has(options[0] + 1, (uint8_t)(typed_length - 1));
            bool w2_e1 = false;
            char w2[KB_MAX_WORD + 1]; uint8_t w2l = 0;
            if (w2_ok) {
                memcpy(w2, options[0] + 1, typed_length - 1); w2l = (uint8_t)(typed_length - 1); w2[w2l] = 0;
            } else if (typed_length >= 5) {
                w2_e1 = kb_words_find_edit1(options[0] + 1, (uint8_t)(typed_length - 1), w2, &w2l);
            }
            if (w2_ok || w2_e1) {
                cands[ncand].is_pair = true;
                cands[ncand].w2_edit1 = w2_e1;
                memcpy(cands[ncand].w1, tmp, plen + 1); cands[ncand].l1 = (uint8_t)(plen + 1);
                memcpy(cands[ncand].w2, w2, w2l); cands[ncand].l2 = w2l;
                ncand++;
            }
        }
    }
    // 3) Shift space LEFT: prev[:-1] + " " + (prev[-1] + cur)
    //    v4.1 guard: never tear apart a short valid prev word ("eu so" must not become "e uso")
    if (plen >= 2 && typed_length + 1 <= KB_MAX_WORD && !(prev_in_dict && plen <= 3)) {
        tmp[0] = plow[plen - 1]; memcpy(tmp + 1, options[0], typed_length);
        if (kb_words_has(plow, (uint8_t)(plen - 1)) && kb_words_has(tmp, (uint8_t)(typed_length + 1)) && ncand < 5) {
            cands[ncand].is_pair = true;
            memcpy(cands[ncand].w1, plow, plen - 1); cands[ncand].l1 = (uint8_t)(plen - 1);
            memcpy(cands[ncand].w2, tmp, typed_length + 1); cands[ncand].l2 = (uint8_t)(typed_length + 1);
            ncand++;
        }
    }
    // 4) Dropped extra leading char matching end of prev word ("tudo obem" -> "tudo bem")
    if (!cur_in_dict && prev_in_dict && typed_length >= 3 && options[0][0] == plow[plen - 1] &&
        ncand < 5 && !cur_accent_fix) {
        bool w2_ok = kb_words_has(options[0] + 1, (uint8_t)(typed_length - 1));
        bool w2_e1 = false;
        char w2[KB_MAX_WORD + 1]; uint8_t w2l = 0;
        if (w2_ok) {
            memcpy(w2, options[0] + 1, typed_length - 1); w2l = (uint8_t)(typed_length - 1); w2[w2l] = 0;
        } else if (typed_length >= 5) {
            w2_e1 = kb_words_find_edit1(options[0] + 1, (uint8_t)(typed_length - 1), w2, &w2l);
        }
        if (w2_ok || w2_e1) {
            cands[ncand].is_pair = true;
            cands[ncand].w2_edit1 = w2_e1;
            memcpy(cands[ncand].w1, plow, plen); cands[ncand].l1 = plen;
            memcpy(cands[ncand].w2, w2, w2l); cands[ncand].l2 = w2l;
            ncand++;
        }
    }
    if (ncand == 0) return false;

    // Score original 2-word pair vs candidates using v4 GRU from state BEFORE prev_word!
    gru_state_t pre_st;
    if (lat_len >= 2) pre_st = lat[lat_len - 2].beam_state[0];
    else pre_st = lat_base_state;

    float base_sc = -30.0f;
    uint16_t ptid = punct_tok_id(trigger_char);
    if (gru_v4_ready() && lat_base_valid) {
        gru_pred_t pr1, pr2;
        gru_state_t mid;
        gru_v4_predict(&pre_st, &pr1);
        base_sc = gru_v4_score(&pr1, plow, plen, kb_words_rank(plow, plen));
        gru_v4_step(&pre_st, plow, plen, &mid);
        gru_v4_predict(&mid, &pr2);
        base_sc += gru_v4_score(&pr2, options[0], typed_length, kb_words_rank(options[0], typed_length));
        // v4.1.1: an "invalid" word that has a clean single-word fix (accent / 1-edit) is
        // probably just a typo, not half of a space-shift: score its FIXED form with a small
        // typo penalty. Scoring the raw OOV string (-14 nats) let junk pairs like
        // ("jogaram","útil") or ("pão","tipo") beat the real single-word fixes.
        char fw[KB_MAX_WORD + 1]; uint8_t fwl = 0;
        bool prev_fixable = !prev_in_dict && kb_words_find_edit1(plow, plen, fw, &fwl);
        // v4.1.1: when the merge candidate IS the prev word's own 1-edit fix ("als o" ->
        // "also" == fix("als") + absorbed "o"), the merge is almost certainly the truth:
        // keep the raw -5 invalid penalty for prev instead of the fixed-form base.
        if (ncand > 0 && !cands[0].is_pair && cands[0].l1 == fwl && memcmp(cands[0].w1, fw, fwl) == 0) {
            prev_fixable = false;
        }
        if (prev_fixable) {
            base_sc += gru_v4_score(&pr1, fw, fwl, kb_words_rank(fw, fwl)) - gru_v4_score(&pr1, plow, plen, 0) - 1.5f;
        } else if (!prev_in_dict) {
            base_sc -= 5.0f;
        }
        // v4.1.1: same rule for cur -- a merge candidate absorbs cur entirely ("a rea" ->
        // "area"/"are"), so cur's own 1-edit fix must not outbid the merge.
        bool cur_merge_absorbed = false;
        for (uint8_t i = 0; i < ncand; i++) {
            if (!cands[i].is_pair) { cur_merge_absorbed = true; break; }
        }
        if (!cur_in_dict && !cur_merge_absorbed && kb_words_find_edit1(options[0], typed_length, fw, &fwl)) {
            base_sc += gru_v4_score(&pr2, fw, fwl, kb_words_rank(fw, fwl)) - gru_v4_score(&pr2, options[0], typed_length, 0) - 1.5f;
        } else if (!cur_in_dict) {
            base_sc -= 5.0f;
        }
    }

    int best_i = -1;
    float best_sc = base_sc + 2.5f;  // require clear improvement
    for (uint8_t i = 0; i < ncand; i++) {
        float sc = 0.0f;
        if (gru_v4_ready() && lat_base_valid) {
            gru_pred_t pr1, pr2;
            gru_state_t st1;
            gru_v4_predict(&pre_st, &pr1);
            sc = gru_v4_score(&pr1, cands[i].w1, cands[i].l1, kb_words_rank(cands[i].w1, cands[i].l1));
            gru_v4_step(&pre_st, cands[i].w1, cands[i].l1, &st1);
            if (cands[i].is_pair) {
                gru_v4_predict(&st1, &pr2);
                sc += gru_v4_score(&pr2, cands[i].w2, cands[i].l2, kb_words_rank(cands[i].w2, cands[i].l2));
                if (ptid) {
                    gru_state_t st2;
                    gru_v4_step(&st1, cands[i].w2, cands[i].l2, &st2);
                    gru_v4_predict(&st2, &pr2);
                    sc += gru_v4_score_id(&pr2, ptid);
                }
            } else if (ptid) {
                gru_v4_predict(&st1, &pr2);
                sc += gru_v4_score_id(&pr2, ptid);
            }
        }
        if (cands[i].w2_edit1) sc -= 1.5f;  // tail needed a 1-edit fix: require stronger GRU gain
        // v4.1.1: a pair candidate that ALTERS a valid prev word ("the maret" -> "them are")
        // destroys a real word the user typed correctly: require much stronger evidence.
        if (cands[i].is_pair && prev_in_dict &&
            (cands[i].l1 != plen || memcmp(cands[i].w1, plow, plen) != 0)) sc -= 3.5f;
        if (sc > best_sc) { best_sc = sc; best_i = (int)i; }
    }
    if (best_i < 0) return false;

    // Pop prev_word from lattice, emit minimal-diff fix, and push clean word(s) to lattice!
    if (lat_len > 0) lat_len--;
    char orig_pair[KB_MAX_WORD + 2], new_span[KB_MAX_TEXT + 1];
    memcpy(orig_pair, pbuf, plen); orig_pair[plen] = ' ';
    memcpy(orig_pair + plen + 1, typed, typed_length);
    uint8_t nlen = 0;
    if (cands[best_i].is_pair) {
        char fixed[KB_MAX_WORD + 2];
        uint8_t fl = (uint8_t)(cands[best_i].l1 + 1 + cands[best_i].l2);
        memcpy(fixed, cands[best_i].w1, cands[best_i].l1);
        fixed[cands[best_i].l1] = ' ';
        memcpy(fixed + cands[best_i].l1 + 1, cands[best_i].w2, cands[best_i].l2);
        recase_word(fixed, fl, orig_pair, total, pstart);
        memcpy(new_span, fixed, fl);
        new_span[fl] = trigger_char;
        new_span[fl + 1] = 0;
        nlen = (uint8_t)(fl + 1);
        kb_trace("sp-fix", new_span, (int32_t)((best_sc - base_sc) * 100.0f), 0);
        emit_span_diff(pstart, new_span, nlen);
        lat_push_single(pstart, fixed, cands[best_i].l1, cands[best_i].w1,
                        kb_words_rank(cands[best_i].w1, cands[best_i].l1), ' ');
        lat_push_single((uint16_t)(pstart + cands[best_i].l1 + 1), fixed + cands[best_i].l1 + 1, cands[best_i].l2,
                        cands[best_i].w2, kb_words_rank(cands[best_i].w2, cands[best_i].l2), trigger_char);
    } else {
        char fixed[KB_MAX_WORD + 1];
        uint8_t fl = cands[best_i].l1;
        memcpy(fixed, cands[best_i].w1, fl);
        recase_word(fixed, fl, orig_pair, plen, pstart);
        memcpy(new_span, fixed, fl);
        new_span[fl] = trigger_char;
        new_span[fl + 1] = 0;
        nlen = (uint8_t)(fl + 1);
        kb_trace("sp-fix", new_span, (int32_t)((best_sc - base_sc) * 100.0f), 0);
        emit_span_diff(pstart, new_span, nlen);
        lat_push_single(pstart, fixed, fl, cands[best_i].w1,
                        kb_words_rank(cands[best_i].w1, fl), trigger_char);
    }
    return true;
}

// --- Auto-capitalization in place (0 ms) ---
static bool maybe_auto_cap_inplace(char *out_scr) {
    memcpy(out_scr, typed, typed_length);
    bool all_lower = true;
    for (uint8_t i = 0; i < typed_length; i++) {
        if (ms_is_upper((uint8_t)typed[i])) { all_lower = false; break; }
    }
    if (!all_lower) return false;
    bool changed = false;
    if (proper_cap_lookup(options[0], typed_length, out_scr)) {
        changed = (memcmp(out_scr, typed, typed_length) != 0);
    } else if (is_after_sentence_punct(word_start)) {
        out_scr[0] = (char)ms_toupper((uint8_t)out_scr[0]);
        changed = (out_scr[0] != typed[0]);
    }
    if (!changed) return false;
    char span[KB_MAX_TEXT + 1];
    memcpy(span, out_scr, typed_length);
    span[typed_length] = trigger_char;
    span[typed_length + 1] = 0;
    emit_span_diff(word_start, span, (uint8_t)(typed_length + 1));
    return true;
}

// --- Candidate collection (Tier-1 MKW3, Silakka54 first-letter + 2/3-edit) ---
static void insert_opt2(const char *word, uint8_t length, uint8_t rank, uint8_t edits) {
    int16_t sc = (int16_t)rank - (int16_t)edits * 260;
    for (uint8_t i = 0; i < option2_count; i++) {
        if (option2_length[i] == length && memcmp(options2[i], word, length) == 0) return;
    }
    uint8_t pos = option2_count;
    if (pos == MAX_TWO_EDIT) {
        int16_t worst = (int16_t)option2_rank[MAX_TWO_EDIT - 1] - (int16_t)option2_edits[MAX_TWO_EDIT - 1] * 260;
        if (sc <= worst) return;
        pos = MAX_TWO_EDIT - 1;
    } else {
        option2_count++;
    }
    while (pos > 0) {
        int16_t prev_sc = (int16_t)option2_rank[pos - 1] - (int16_t)option2_edits[pos - 1] * 260;
        if (prev_sc >= sc) break;
        memcpy(options2[pos], options2[pos - 1], option2_length[pos - 1]);
        option2_length[pos] = option2_length[pos - 1];
        option2_rank[pos] = option2_rank[pos - 1];
        option2_edits[pos] = option2_edits[pos - 1];
        pos--;
    }
    memcpy(options2[pos], word, length);
    option2_length[pos] = length;
    option2_rank[pos] = rank;
    option2_edits[pos] = edits;
}

static void consider(const char *word, uint8_t length, uint8_t rank) {
    if (length < KB_MIN_FIX_LETTERS) return;
    bool pt = (active_lang == KB_LANG_PT);
    uint8_t w0 = pt ? ms_strip_accent((uint8_t)word[0]) : (uint8_t)word[0];
    uint8_t t0 = pt ? ms_strip_accent((uint8_t)options[0][0]) : (uint8_t)options[0][0];

    if (scanning_extra_first) {
        if (w0 == t0) return;
        if (!one_edit_stripped(options[0], option_length[0], word, length, pt)) return;
        for (uint8_t i = 1; i < option_count; i++) {
            if (option_length[i] == length && memcmp(options[i], word, length) == 0) return;
        }
        if (option_count == OPTIONS) return;
        uint8_t at = option_count++;
        memcpy(options[at], word, length);
        option_length[at] = length;
        option_rank[at] = rank;
        option_edits[at] = 1;
        return;
    }

    if (w0 != t0) return;
    bool is_acc = pt && accent_add_only(options[0], option_length[0], word, length);
    bool is_one = !is_acc && one_edit_stripped(options[0], option_length[0], word, length, pt);
    if (is_acc || is_one) {
        for (uint8_t i = 1; i < option_count; i++) {
            if (option_length[i] == length && memcmp(options[i], word, length) == 0) return;
        }
        if (option_count == OPTIONS) return;
        uint8_t at = option_count++;
        memcpy(options[at], word, length);
        option_length[at] = length;
        option_rank[at] = rank;
        option_edits[at] = is_acc ? 0 : 1;
        return;
    }

    if (option_count == 1 && option_length[0] >= 5 && length >= 4) {
        uint8_t max_k = (option_length[0] >= 7 && length >= 6 && rank >= 45) ? 3 : 2;
        uint8_t d = dl_distance(options[0], option_length[0], word, length, max_k, pt);
        if (d == 2 || d == 3) insert_opt2(word, length, rank, d);
    }
}

static int16_t fast_cand_score(uint8_t idx, const char *prev_w, uint8_t prev_l) {
    int16_t sc = (int16_t)option_rank[idx];
    if (prev_l > 0) sc += (int16_t)(kb_bigram_score(prev_w, prev_l, options[idx], option_length[idx]) >> 1);
    uint8_t ed = option_edits[idx];
    if (ed == 0) sc += 120;
    else if (ed == 1) sc -= (int16_t)((-slip_weight_of(options[0], option_length[0], options[idx], option_length[idx], 1)) * 8.0f);
    else if (ed == 2) sc -= 110;
    else sc -= 165;
    return sc;
}

static void finish_scan_and_score(void) {
    job = JOB_IDLE;
#ifdef V4_DEBUG
    fprintf(stderr, "[scan] typed=%s n1=%u n2=%u lang=%d\n", options[0], option_count, option2_count, (int)active_lang);
    for (uint8_t i = 1; i < option_count; i++) fprintf(stderr, "   cand%d=%s rank=%u edits=%u\n", i, options[i], option_rank[i], option_edits[i]);
    for (uint8_t i = 0; i < option2_count && i < 4; i++) fprintf(stderr, "   opt2=%s rank=%u edits=%u\n", options2[i], option2_rank[i], option2_edits[i]);
#endif
    if (option_count == 1 && option2_count > 0) {
        two_edit_fix = true;
        for (uint8_t i = 0; i < option2_count && option_count < OPTIONS; i++) {
            memcpy(options[option_count], options2[i], option2_length[i]);
            option_length[option_count] = option2_length[i];
            option_rank[option_count] = option2_rank[i];
            option_edits[option_count] = option2_edits[i];
            option_count++;
        }
    }
    if (option_count == 1) {
        if (typed_length >= 3 && typed_length <= 15) {
            memcpy(last_unfixed, options[0], typed_length);
            last_unfixed_len = typed_length;
            last_unfixed_start = word_start;
            last_unfixed_erased = false;
        }
        lat_push_single(word_start, typed, typed_length, options[0], 0, trigger_char);
        return;
    }

    // Sort candidates [1..option_count-1] by fast Flash unigram+bigram+Silakka54 score
    uint16_t pstart; uint8_t plen = 0;
    char pbuf[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
    if (!find_prev_word(word_start, &pstart, &plen, pbuf, plow)) plen = 0;
    const uint8_t plow_len = plen;

    int16_t fsc[OPTIONS];
    for (uint8_t i = 1; i < option_count; i++) fsc[i] = fast_cand_score(i, plow, plen);
    for (uint8_t i = 2; i < option_count; i++) {
        int16_t si = fsc[i];
        char tw[KB_MAX_WORD + 1];
        uint8_t tl = option_length[i], tr = option_rank[i], te = option_edits[i];
        memcpy(tw, options[i], tl);
        uint8_t j = i;
        while (j > 1 && fsc[j - 1] < si) {
            fsc[j] = fsc[j - 1];
            memcpy(options[j], options[j - 1], option_length[j - 1]);
            option_length[j] = option_length[j - 1];
            option_rank[j] = option_rank[j - 1];
            option_edits[j] = option_edits[j - 1];
            j--;
        }
        fsc[j] = si;
        memcpy(options[j], tw, tl);
        option_length[j] = tl;
        option_rank[j] = tr;
        option_edits[j] = te;
    }

    // Never fast-fix by merely chopping a trailing 's' or 'r' -- but only when the TYPED word is
    // itself valid (protects rare plurals / PT infinitives like "censurar"); junk like "printr"
    // (real fix: "printer") must stay fixable.
    bool chops_sr = (option_count >= 2 && typed_length == option_length[1] + 1 &&
                     memcmp(options[0], options[1], option_length[1]) == 0 &&
                     (options[0][typed_length - 1] == 's' || options[0][typed_length - 1] == 'r') &&
                     kb_words_has(options[0], typed_length));

    // Loanword + short-homograph guard: never blind-accent a word that is valid in the OTHER
    // language ("panic" stays "panic"; 1-3 letter EN/PT homographs "so"->"so", "no", "do", "as",
    // "a", "e" defer to the GRU lattice, which needs real PT context to flip them to "só"/"nó"/...).
    bool other_lang_word = (active_lang == KB_LANG_PT) && option_edits[1] == 0 &&
                           lang_auto_other_dict_has(options[0], typed_length, active_lang);

    // v4.1.1: a typed junk word that is a VALID English loanword ("boot", "support", "ranked",
    // "gameplay" typed in PT mode) must never be edited into a PT near-match ("bot", "suporte"):
    // block 1+ edit fixes too, not just blind accents.
    if (active_lang == KB_LANG_PT && !other_lang_word && option_edits[1] >= 1 &&
        lang_auto_other_tier1_has(options[0], typed_length, active_lang)) {
        other_lang_word = true;
    }

    // v4.1.1: chop-vs-insert routing -- when the top candidate is merely a trailing chop of the
    // typed word ("printr"->"print", "wanta"->"want") but another 1-edit candidate exists
    // ("printer", "wants"), the fast Flash rank can't tell them apart: defer to the GRU, whose
    // slip weights + bigram context resolve "the printer is working" vs "the print is working".
    // Exception: a trailing DOUBLED char ("cedoo", "youu") is the classic double-tap signature:
    // the chop IS the fix, commit it instantly.
    bool chop_vs_ed1 = false;
    if (option_count > 2 && option_edits[1] == 1 &&
        is_deletion_of(options[0], typed_length, options[1], option_length[1]) &&
        !(typed_length >= 2 && (uint8_t)options[0][typed_length - 1] == (uint8_t)options[0][typed_length - 2])) {
        for (uint8_t i = 2; i < option_count; i++) {
            if (option_edits[i] == 1) { chop_vs_ed1 = true; break; }
        }
    }

    // v4.1.1: contraction guard -- if a candidate restores a dropped apostrophe ("we've" for
    // "weve"), the Flash rank can pick a wrong real word ("were") first; let the GRU decide.
    bool typed_has_apos_fast = false;
    for (uint8_t i = 0; i < typed_length; i++) {
        if (options[0][i] == '\'') { typed_has_apos_fast = true; break; }
    }
    bool contraction_cand = false;
    if (!typed_has_apos_fast) {
        for (uint8_t i = 1; i < option_count && i < 6; i++) {
            for (uint8_t j = 0; j < option_length[i]; j++) {
                if (options[i][j] == '\'') { contraction_cand = true; break; }
            }
            if (contraction_cand) break;
        }
    }

    // <2ms INSTANT FAST-PATH for unambiguous typos & PT auto-accents!
    bool fast_win = false;
    if (!chops_sr && !other_lang_word && !chop_vs_ed1 && option_count == 2) {
        if (option_edits[1] == 0) fast_win = true;
        else if (option_edits[1] == 1 && option_rank[1] >= 35 && typed_length >= 3) fast_win = true;
        else if (option_edits[1] == 2 && option_rank[1] >= 50 && typed_length >= 6) fast_win = true;
        else if (option_edits[1] == 3 && option_rank[1] >= 45 && typed_length >= 7) fast_win = true;
    } else if (!chops_sr && !other_lang_word && !chop_vs_ed1 && option_count > 2) {
        if (option_edits[1] == 0 && option_edits[2] > 0) fast_win = true;
        else if (option_edits[1] <= 1 && option_rank[1] >= 115 && (fsc[1] - fsc[2]) >= 40 && typed_length >= 3) fast_win = true;
        else if (option_edits[1] == 2 && option_edits[2] == 3 && option_rank[1] >= 55 && typed_length >= 7) fast_win = true;
        else if (option_edits[1] == 3 && option_rank[1] >= 75 && (fsc[1] - fsc[2]) >= 40 && typed_length >= 7) fast_win = true;
    }

    if (fast_win && contraction_cand) {
        bool winner_is_contraction = false;
        for (uint8_t j = 0; j < option_length[1]; j++) {
            if (options[1][j] == '\'') { winner_is_contraction = true; break; }
        }
        if (!winner_is_contraction) fast_win = false;  // defer: GRU applies the contraction prior
    }
    if (fast_win) {
        char fixed[KB_MAX_TEXT + 1];
        uint8_t fl = option_length[1];
        memcpy(fixed, options[1], fl);
        recase_word(fixed, fl, typed, typed_length, word_start);
        fixed[fl] = trigger_char; fixed[fl + 1] = 0;
        kb_trace("fast-fix", fixed, fsc[1], option_rank[1]);
        emit_span_diff(word_start, fixed, (uint8_t)(fl + 1));
        ms_learn_on_fix(options[0], typed_length, options[1], fl, plow, plow_len, last_char_at_ms);
        last_unfixed_len = 0;
        lat_push_single(word_start, fixed, fl, options[1], option_rank[1], trigger_char);
        return;
    }

    // Score top-4 candidates immediately with v4 GRU (~0.15 ms!)
    uint8_t n_sc = option_count < (1 + MAX_SCORE_CANDIDATES) ? option_count : (1 + MAX_SCORE_CANDIDATES);
    float scores[1 + MAX_SCORE_CANDIDATES];
    gru_pred_t pr;
    bool have_gru = gru_v4_ready() && lat_base_valid;
    if (have_gru) gru_v4_predict(lat_prev_state(lat_best_beam_idx()), &pr);

    // Unknown typed word has OOV log-prob penalty (-14.5 baseline)
    // v4.1 learner: user dictionary boosts words the user keeps reverting to
    float keep_lp = (have_gru ? (gru_v4_score(&pr, options[0], typed_length, 0) - 5.0f) : -14.0f)
                    + ms_learn_word_bonus(options[0], typed_length);
    scores[0] = keep_lp;
    // v4.1.1: if any candidate is a trailing chop of the typed word ("printr"->"print"),
    // candidates that COMPLETE the typed word ("printer") keep a char the user typed on
    // purpose: a modest bonus lets the GRU + bigram context pick them over the chop.
    bool any_deletion_cand = false;
    bool typed_has_apos = false;
    for (uint8_t i = 0; i < typed_length; i++) {
        if (options[0][i] == '\'') { typed_has_apos = true; break; }
    }
    for (uint8_t i = 1; i < n_sc; i++) {
        if (option_edits[i] == 1 &&
            is_deletion_of(options[0], typed_length, options[i], option_length[i])) {
            any_deletion_cand = true;
            break;
        }
    }
    uint8_t best_i = 0;
    float top = scores[0];
    for (uint8_t i = 1; i < n_sc; i++) {
        float lp = have_gru ? gru_v4_score(&pr, options[i], option_length[i], option_rank[i]) : -10.0f;
        float sw = slip_weight_of(options[0], option_length[0], options[i], option_length[i], option_edits[i]);
        // v4.1 learner: personal dictionary + bigram + learned opposite-hand transposition (< 40 ms)
        lp += ms_learn_word_bonus(options[i], option_length[i]);
        if (plow_len) lp += ms_learn_bigram_bonus(plow, plow_len, options[i], option_length[i]);
        lp += ms_learn_motor_bonus(options[0], option_length[0], options[i], option_length[i],
                                   ms_learn_flight_ms());
        if (any_deletion_cand && option_edits[i] == 1) {
            // a deletion candidate silently drops a typed char; candidates that keep every
            // typed char (insertion / transposition / substitution) are more plausible
            if (option_length[i] == typed_length + 1) lp += 1.5f;
            else if (option_length[i] == typed_length) lp += 1.0f;
        }
        if (!typed_has_apos) {
            for (uint8_t j = 0; j < option_length[i]; j++) {
                if (options[i][j] == '\'') { lp += 1.5f; break; }  // contraction ("weve" -> "we've")
            }
        }
        scores[i] = lp + sw;
        if (scores[i] > top) { top = scores[i]; best_i = i; }
    }
    float total = 0.0f;
    for (uint8_t i = 0; i < n_sc; i++) total += expf(scores[i] - top);
    float post = 1.0f / total;

#ifdef V4_DEBUG
    { float dbg_top = -1e30f; for (uint8_t i = 0; i < n_sc; i++) if (scores[i] > dbg_top) dbg_top = scores[i];
      fprintf(stderr, "[score] fast_win=%d post=%.3f top=%.2f keep=%.2f\n", (int)fast_win, post, dbg_top, scores[0]); }
#endif
    if (best_i > 0 && post >= ms_learn_fix_threshold(KB_FIX_AT)) {  // v4.1 adaptive tau
        char fixed[KB_MAX_TEXT + 1];
        uint8_t fl = option_length[best_i];
        memcpy(fixed, options[best_i], fl);
        recase_word(fixed, fl, typed, typed_length, word_start);
        fixed[fl] = trigger_char; fixed[fl + 1] = 0;
        kb_trace("v4-fix", fixed, (int32_t)(post * 100.0f), 0);
        emit_span_diff(word_start, fixed, (uint8_t)(fl + 1));
        ms_learn_on_fix(options[0], typed_length, options[best_i], fl, plow, plow_len, last_char_at_ms);
        last_unfixed_len = 0;
        lat_push_single(word_start, fixed, fl, options[best_i], option_rank[best_i], trigger_char);
        return;
    }

    // Ambiguous typo (e.g. "mny" -> "my"/"many"): defer top candidates into 5-word Viterbi lattice!
    if (typed_length >= 3 && typed_length <= 15) {
        memcpy(last_unfixed, options[0], typed_length);
        last_unfixed_len = typed_length;
        last_unfixed_start = word_start;
        last_unfixed_erased = false;
    }
    char lcands[LAT_BEAM][KB_MAX_WORD + 1];
    uint8_t lcl[LAT_BEAM], lcr[LAT_BEAM];
    float lmo[LAT_BEAM];
    uint8_t ln = 0;
    memcpy(lcands[0], options[0], typed_length); lcands[0][typed_length] = 0;
    lcl[0] = typed_length; lcr[0] = 0; lmo[0] = -3.5f; ln = 1;
    // Add top-2 scoring candidates to lattice
    bool used[1 + MAX_SCORE_CANDIDATES] = {false};
    for (uint8_t k = 0; k < 2 && ln < LAT_BEAM; k++) {
        uint8_t bi = 0; float bv = -1e30f;
        for (uint8_t i = 1; i < n_sc; i++) {
            if (!used[i] && scores[i] > bv) { bv = scores[i]; bi = i; }
        }
        if (!bi) break;
        used[bi] = true;
        memcpy(lcands[ln], options[bi], option_length[bi]); lcands[ln][option_length[bi]] = 0;
        lcl[ln] = option_length[bi]; lcr[ln] = option_rank[bi];
        lmo[ln] = slip_weight_of(options[0], typed_length, options[bi], option_length[bi], option_edits[bi]);
        if (any_deletion_cand && option_edits[bi] == 1) {
            if (option_length[bi] == typed_length + 1) lmo[ln] += 1.5f;
            else if (option_length[bi] == typed_length) lmo[ln] += 1.0f;
        }
        if (!typed_has_apos) {
            for (uint8_t j = 0; j < option_length[bi]; j++) {
                if (options[bi][j] == '\'') { lmo[ln] += 1.5f; break; }
            }
        }
        ln++;
    }
    lat_push_and_maybe_commit(word_start, typed, typed_length, trigger_char, false, ln, lcands, lcl, lcr, lmo);
}

// v4.2 Step 1.2: subject-verb agreement fix (he dose -> he does, has ben -> has been).
// Fires only when the previous committed word matches the rule's left trigger, the
// typed word is exactly the mis-agreeing form, and (when the GRU is available) the
// model does not actively prefer the wrong form -- a do-no-harm guard.
static bool try_agreement(uint16_t from) {
    if (active_lang != KB_LANG_EN) return false;
    uint16_t ps; uint8_t pl = 0;
    char pb[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
    if (!find_prev_word(from, &ps, &pl, pb, plow)) return false;
    for (uint8_t k = 0; k < (uint8_t)(sizeof(KB_AGREEMENT) / sizeof(KB_AGREEMENT[0])); k++) {
        const kb_agree_t *a = &KB_AGREEMENT[k];
        uint8_t wl = (uint8_t)strlen(a->wrong);
        if (pl != strlen(a->left) || memcmp(plow, a->left, pl) != 0) continue;
        if (typed_length != wl || memcmp(options[0], a->wrong, wl) != 0) continue;
        uint8_t rl = (uint8_t)strlen(a->right);
        if (!kb_words_has(a->right, rl)) continue;
        if (gru_v4_ready() && lat_base_valid) {
            gru_pred_t pr;
            gru_v4_predict(lat_prev_state(lat_best_beam_idx()), &pr);
            float lp_r = gru_v4_score(&pr, a->right, rl, kb_words_rank(a->right, rl));
            float lp_w = gru_v4_score(&pr, a->wrong, wl, kb_words_rank(a->wrong, wl));
            if (lp_r < lp_w) continue;  // model actively prefers the typed form: keep it
        }
        char fixed[KB_MAX_TEXT + 1];
        memcpy(fixed, a->right, rl);
        recase_word(fixed, rl, typed, typed_length, word_start);
        fixed[rl] = trigger_char; fixed[rl + 1] = 0;
        emit_span_diff(word_start, fixed, (uint8_t)(rl + 1));
        ms_learn_on_fix(options[0], typed_length, a->right, rl, NULL, 0, last_char_at_ms);
        lat_push_single(word_start, fixed, rl, a->right, kb_words_rank(a->right, rl), trigger_char);
        kb_trace("agree-fix", fixed, 0, 0);
        return true;
    }
    return false;
}

static void look(void) {
    uint16_t end = (uint16_t)(line_length - 1), from = end;
    while (from > 0 && !is_fix_trigger(line[from - 1])) from--;
    job = JOB_IDLE;
    if (end - from == 0 || end - from > KB_MAX_WORD) {
        lat_reset();
        return;
    }
    typed_length = (uint8_t)(end - from);
    for (uint8_t i = 0; i < typed_length; i++) {
        uint8_t c = (uint8_t)(typed[i] = line[from + i]);
        if (!ms_is_letter(c) && !(c == '\'' && i > 0 && i + 1 < typed_length)) {
            lat_reset();
            return;
        }
        options[0][i] = (char)ms_tolower(c);
    }
    options[0][typed_length] = 0;
    option_length[0] = typed_length;
    word_start = from;
#ifdef V4_DEBUG
    fprintf(stderr, "[look] word=%s trig=%c dict=%d\n", options[0], trigger_char, kb_words_has(options[0], typed_length));
#endif
    two_edit_fix = false;
    option2_count = 0;

    // v4.1: camelCase / PascalCase identifiers are code -> Syntax-Lock, never fix.
    // v4.1.1: exempt known proper nouns ("GitHub", "macOS", "YouTube") -- they are prose,
    // and freezing the whole line on them blocked legit fixes ("...no GitHub depoi do commit").
    {
        bool proper = false;
        if (typed_length <= KB_MAX_WORD) {
            char low[KB_MAX_WORD + 1], cap[KB_MAX_WORD + 1];
            for (uint8_t i = 0; i < typed_length; i++) low[i] = (char)ms_tolower((uint8_t)typed[i]);
            if (proper_cap_lookup(low, typed_length, cap) && memcmp(cap, typed, typed_length) == 0) {
                proper = true;
            }
        }
        if (!proper) {
            for (uint8_t i = 1; i < typed_length; i++) {
                if (ms_is_upper((uint8_t)typed[i]) && !ms_is_upper((uint8_t)typed[i - 1]) && ms_is_letter((uint8_t)typed[i - 1])) {
                    syntax_locked = true;
                    lat_reset();
                    return;
                }
            }
        }
    }

    // v4.1: classify any pending backspace (D) -> retype (R) edit intent (Gboard-style learner)
    {
        uint16_t ps; uint8_t pl = 0; char pb[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
        const char *prev = find_prev_word(from, &ps, &pl, pb, plow) ? plow : NULL;
        ms_learn_word_boundary(last_char_at_ms, options[0], typed_length, prev, pl);
    }

    // v4.1: static tech/dev loanwords (PT mode) are never fixed or accented ("o kernel deu panic")
    if (active_lang == KB_LANG_PT && tech_no_accent(options[0], typed_length)) {
        lat_push_single(word_start, typed, typed_length, options[0], 1, trigger_char);
        return;
    }

    // 0) Session ignore-list (words user undid via 1-tap Backspace)
    if (is_ignored_word(options[0], typed_length)) {
        lat_push_single(word_start, typed, typed_length, options[0], kb_words_rank(options[0], typed_length), trigger_char);
        return;
    }

    // 0.5) Personal self-learned typo cache (0.05 ms!)
    {
        char learned[16]; uint8_t llen = 0;
        if (personal_lookup(options[0], typed_length, learned, &llen)) {
            char fixed[KB_MAX_TEXT + 1];
            memcpy(fixed, learned, llen);
            recase_word(fixed, llen, typed, typed_length, word_start);
            fixed[llen] = trigger_char; fixed[llen + 1] = 0;
            emit_span_diff(word_start, fixed, (uint8_t)(llen + 1));
            last_unfixed_len = 0;
            lat_push_single(word_start, fixed, llen, learned, kb_words_rank(learned, llen), trigger_char);
            return;
        }
    }

    // 0.7) v4.2 Step 1.2: subject-verb agreement (he dose -> he does, has ben -> has been)
    if (try_agreement(from)) return;

    // 1) Mandatory PT-BR "pq" -> 4 porquês
    if (handle_pt_pq()) return;

    bool cur_in_dict = kb_words_has(options[0], typed_length);

    // Self-learning check: user erased unfixed word and typed a real word within 3 edits
    if (cur_in_dict && last_unfixed_erased && last_unfixed_len >= 3 && word_start == last_unfixed_start) {
        uint8_t d = dl_distance(last_unfixed, last_unfixed_len, options[0], typed_length, 3, active_lang == KB_LANG_PT);
        if (d >= 1 && d <= 3) personal_learn(last_unfixed, last_unfixed_len, options[0], typed_length);
        last_unfixed_len = 0; last_unfixed_erased = false;
    } else if (cur_in_dict) {
        last_unfixed_len = 0; last_unfixed_erased = false;
    }

    // 2) Space-shift / merge check across (prev_word, cur_word)
    if (try_space_shift(from, cur_in_dict)) return;

    if (cur_in_dict) {
        // 3) Real word: check single-word contextual confusable group + defer into Viterbi lattice!
        // v4.1.1: word-1 confusables ("nos deveriamos", "esta tudo") also enter the lattice --
        // right-hand context can still resolve them; only the IMMEDIATE left-context commit
        // is gated on having a predecessor.
        if (load_confusables() && gru_v4_ready() && lat_base_valid) {
            bool have_left_ctx = (word_start > 0 || trigger_char != ' ');
            // previous on-screen word (lowercased) for the PT homograph grammar priors
            uint16_t ppos_l; uint8_t plen_l = 0;
            char pbuf_l[KB_MAX_WORD + 1], plow_buf[KB_MAX_WORD + 1];
            if (!find_prev_word(from, &ppos_l, &plen_l, pbuf_l, plow_buf)) plen_l = 0;
            const uint8_t plow_len = plen_l;
            gru_pred_t pr;
            gru_v4_predict(lat_prev_state(lat_best_beam_idx()), &pr);
            float lp0 = gru_v4_score(&pr, options[0], typed_length, option_rank[0]);
            uint8_t best_i = 0; float best_lp = -1e30f, second_lp = -1e30f;
            float lps[OPTIONS]; lps[0] = lp0;
            for (uint8_t i = 1; i < option_count; i++) {
                float lp = gru_v4_score(&pr, options[i], option_length[i], option_rank[i]);
                lps[i] = lp;
                if (lp > best_lp) { second_lp = best_lp; best_lp = lp; best_i = i; }
                else if (lp > second_lp) { second_lp = lp; }
            }
            float gain = best_lp - lp0;
            float gap = (option_count > 2) ? (best_lp - second_lp) : 10.0f;
            // v4.1: 1-2 letter confusables ("e"/"é", "a"/"há") need right-hand context --
            // defer them into the Viterbi lattice instead of committing on left context alone.
            bool short_conf = (typed_length <= 2);
            if (have_left_ctx && best_i > 0 && !short_conf && gain >= KB_CONFUSABLE_MARGIN && gap >= 1.0f) {
                char fixed[KB_MAX_TEXT + 1];
                uint8_t fl = option_length[best_i];
                memcpy(fixed, options[best_i], fl);
                recase_word(fixed, fl, typed, typed_length, word_start);
                fixed[fl] = trigger_char; fixed[fl + 1] = 0;
                kb_trace("ctx-fix", fixed, (int32_t)(gain * 100.0f), 0);
                emit_span_diff(word_start, fixed, (uint8_t)(fl + 1));
                ms_learn_on_fix(options[0], typed_length, options[best_i], fl, NULL, 0, last_char_at_ms);
                lat_push_single(word_start, fixed, fl, options[best_i], option_rank[best_i], trigger_char);
                return;
            }
            // Keep on screen for now, but push top confusable(s) into the Viterbi lattice so right context can resolve!
            char scr[KB_MAX_WORD + 1];
            maybe_auto_cap_inplace(scr);
            char lcands[LAT_BEAM][KB_MAX_WORD + 1];
            uint8_t lcl[LAT_BEAM], lcr[LAT_BEAM];
            float lmo[LAT_BEAM];
            uint8_t ln = 0;
            memcpy(lcands[0], options[0], typed_length); lcands[0][typed_length] = 0;
            lcl[0] = typed_length; lcr[0] = option_rank[0]; lmo[0] = 0.0f; ln = 1;
            bool used[OPTIONS] = {false};
            for (uint8_t k = 0; k < 2 && ln < LAT_BEAM; k++) {
                uint8_t bi = 0; float bv = -1e30f;
                for (uint8_t i = 1; i < option_count; i++) {
                    if (!used[i] && lps[i] > bv) { bv = lps[i]; bi = i; }
                }
                if (!bi) break;
                used[bi] = true;
                memcpy(lcands[ln], options[bi], option_length[bi]); lcands[ln][option_length[bi]] = 0;
                lcl[ln] = option_length[bi]; lcr[ln] = option_rank[bi];
                lmo[ln] = -2.0f + pt_homograph_prior(plow_buf, plow_len, options[bi], option_length[bi]);
                // the user typed a dead-key accent: candidates that strip it ("às" -> "as")
                // need to overcome a deliberate-typing prior
                {
                    bool typed_acc = false, cand_acc = false;
                    for (uint8_t j = 0; j < typed_length; j++) {
                        if (ms_is_accent_lower((uint8_t)options[0][j]) || ms_is_accent_upper((uint8_t)options[0][j])) { typed_acc = true; break; }
                    }
                    for (uint8_t j = 0; j < option_length[bi]; j++) {
                        if (ms_is_accent_lower((uint8_t)options[bi][j]) || ms_is_accent_upper((uint8_t)options[bi][j])) { cand_acc = true; break; }
                    }
                    if (typed_acc && !cand_acc) lmo[ln] -= 2.0f;
                }
                ln++;
            }
            lat_push_and_maybe_commit(word_start, scr, typed_length, trigger_char, true, ln, lcands, lcl, lcr, lmo);
            return;
        }

        // Plain valid word: 0 ms auto-cap + 1.1 ms pipelined lattice advance!
        char scr[KB_MAX_WORD + 1];
        maybe_auto_cap_inplace(scr);
        lat_push_single(word_start, scr, typed_length, options[0], kb_words_rank(options[0], typed_length), trigger_char);
        return;
    }

    // v4.1.1: Tier-2 Bloom validity guard -- a rare but REAL inflected form ("levo",
    // "volto", "ligaria", "atrase") must never be edited into a commoner near-match.
    // The Bloom bans unaccented PT shortcuts ("nao", "voce"), so accent fixes are unaffected.
    if (typed_length >= 2 && kb_words_bloom_has(options[0], typed_length)) {
        char scr[KB_MAX_WORD + 1];
        maybe_auto_cap_inplace(scr);
        lat_push_single(word_start, scr, typed_length, options[0], 1, trigger_char);
        return;
    }

    // Unknown word: scan Tier-1 MKW3 (primary + accent + Silakka54 first-letter extra spans)
    uint8_t first_ascii = ms_strip_accent((uint8_t)options[0][0]);
    kb_words_span(first_ascii, &scan_block, &scan_end);
    if (active_lang == KB_LANG_PT && (first_ascii == 'a' || first_ascii == 'e' || first_ascii == 'i' ||
                                      first_ascii == 'o' || first_ascii == 'u' || first_ascii == 'c')) {
        kb_words_accent_span(&accent_scan_block, &accent_scan_end);
    } else {
        accent_scan_block = accent_scan_end = 0;
    }
    extra_span_count = 0; extra_span_idx = 0; scanning_extra_first = false;
    uint8_t seen_b[4] = {first_ascii, 0, 0, 0}, nseen = 1;
    if (typed_length >= 2) {
        uint8_t second = ms_strip_accent((uint8_t)options[0][1]);
        if (second >= 'a' && second <= 'z' && second != first_ascii) {
            kb_words_span(second, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
            extra_span_count++; seen_b[nseen++] = second;
        }
    }
    if (first_ascii >= 'a' && first_ascii <= 'z') {
        for (uint8_t ch = 'a'; ch <= 'z' && extra_span_count < 3; ch++) {
            if (silakka_key_dist(first_ascii, ch) == 1) {
                bool dup = false;
                for (uint8_t k = 0; k < nseen; k++) if (seen_b[k] == ch) { dup = true; break; }
                if (!dup) {
                    kb_words_span(ch, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
                    extra_span_count++; seen_b[nseen++] = ch;
                }
            }
        }
    }
    option_count = 1;
    job = JOB_SCAN;
#ifdef V4_DEBUG
    fprintf(stderr, "[look] JOB_SCAN started\n");
#endif
}

static void scan_step(void) {
    uint8_t budget = SCAN_BLOCKS;
    while (budget > 0 && scan_block < scan_end) {
        kb_words_read_block(scan_block++, consider);
        budget--;
    }
    while (budget > 0 && accent_scan_block < accent_scan_end) {
        kb_words_read_block(accent_scan_block++, consider);
        budget--;
    }
    if (scan_block < scan_end || accent_scan_block < accent_scan_end) return;

    if (!scanning_extra_first && extra_span_count > 0) {
        scanning_extra_first = true;
        extra_span_idx = 0;
    }
    if (scanning_extra_first) {
        while (budget > 0 && extra_span_idx < extra_span_count) {
            if (extra_span_start[extra_span_idx] < extra_span_end[extra_span_idx]) {
                kb_words_read_block(extra_span_start[extra_span_idx]++, consider);
                budget--;
            } else {
                extra_span_idx++;
            }
        }
        if (extra_span_idx < extra_span_count) return;
        scanning_extra_first = false;
    }
    finish_scan_and_score();
}

// --- Public API ---
bool kb_open_v4(const uint8_t *v4_model, const uint8_t *words, const uint8_t *bigrams, const uint8_t *bloom, kb_lang_t lang) {
    retro_pending = false;
    if (!gru_v4_ready() && !gru_v4_open(v4_model)) return false;
    if (!kb_words_open(words)) return false;
    kb_bigrams_open(bigrams);
    kb_words_set_bloom(bloom);
    active_lang = lang;
    output_head = output_count = 0;
    mode = KB_FIX_ONLY;
    forget(true);
    return true;
}

// The just-committed word was scanned with the OLD language's dictionary (e.g. "me uamig" typed
// right before the PT flip). Re-run the full fix pipeline on it with the NEW dictionary so the
// mid-sentence EN<->PT switch retroactively fixes it ("me uamig otudo" -> "meu amigo tudo").
static void retro_fix_last_on_swap(void) {
    if (!known || lat_len == 0) return;
    lat_slot_t *sl = &lat[lat_len - 1];
    uint8_t wlen = sl->cand_len[0];
    if (wlen < 3 || wlen > KB_MAX_WORD) return;
    if (kb_words_has(sl->cand[0], wlen)) return;  // valid in the new language: leave it alone
    // Was a REAL old-language word (Tier-1, not an obscure Tier-2 Bloom collision)? Keep it.
    if (sl->cand_rank[0] != 0 && lang_auto_other_tier1_has(sl->cand[0], wlen, active_lang)) return;

    // Snapshot (later calls may invalidate the slot)
    char low[KB_MAX_WORD + 1];
    memcpy(low, sl->cand[0], wlen); low[wlen] = 0;
    char scr[KB_MAX_WORD + 1];
    uint8_t scrl = sl->on_screen_len;
    if (scrl > KB_MAX_WORD) return;
    memcpy(scr, sl->on_screen, scrl); scr[scrl] = 0;
    uint16_t start = sl->start;
    char trig = sl->trigger;
    if (start + scrl >= line_length || start >= LINE_BUF) return;

    // Everything typed after this word's trigger char must survive the fix diff
    uint16_t tail_from = (uint16_t)(start + scrl + 1);
    if (line_length > tail_from) {
        uint16_t tl = (uint16_t)(line_length - tail_from);
        if (tl > KB_MAX_TEXT) return;  // too far back to replay safely: skip
        memcpy(fix_tail, line + tail_from, (size_t)tl);
        fix_tail[tl] = 0;
        fix_tail_len = (uint8_t)tl;
    } else {
        fix_tail_len = 0;
    }

    lat_len--;  // pop: every path below re-pushes a slot
    trigger_char = trig;
    typed_length = scrl;
    memcpy(typed, scr, scrl); typed[scrl] = 0;
    memcpy(options[0], low, wlen); options[0][wlen] = 0;
    option_length[0] = wlen;
    word_start = start;
    two_edit_fix = false;
    option2_count = 0;

    if (is_ignored_word(options[0], wlen)) {
        lat_push_single(word_start, typed, typed_length, options[0], kb_words_rank(options[0], wlen), trigger_char);
        return;
    }
    if (handle_pt_pq()) return;
    // v4.1.1: pass the TRUE validity of the re-scanned word -- hardcoding false defeated the
    // both-words-valid guard and let the retro path merge valid pairs ("ten so" -> PT "tenso")!
    if (try_space_shift(start, kb_words_has(options[0], wlen))) return;

    // Full Tier-1 scan pipeline, run synchronously (~1-2 ms, once per language flip)
    uint8_t first_ascii = ms_strip_accent((uint8_t)options[0][0]);
    kb_words_span(first_ascii, &scan_block, &scan_end);
    if (active_lang == KB_LANG_PT && (first_ascii == 'a' || first_ascii == 'e' || first_ascii == 'i' ||
                                      first_ascii == 'o' || first_ascii == 'u' || first_ascii == 'c')) {
        kb_words_accent_span(&accent_scan_block, &accent_scan_end);
    } else {
        accent_scan_block = accent_scan_end = 0;
    }
    extra_span_count = 0; extra_span_idx = 0; scanning_extra_first = false;
    uint8_t seen_b[4] = {first_ascii, 0, 0, 0}, nseen = 1;
    if (typed_length >= 2) {
        uint8_t second = ms_strip_accent((uint8_t)options[0][1]);
        if (second >= 'a' && second <= 'z' && second != first_ascii) {
            kb_words_span(second, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
            extra_span_count++; seen_b[nseen++] = second;
        }
    }
    if (first_ascii >= 'a' && first_ascii <= 'z') {
        for (uint8_t ch = 'a'; ch <= 'z' && extra_span_count < 3; ch++) {
            if (silakka_key_dist(first_ascii, ch) == 1) {
                bool dup = false;
                for (uint8_t k = 0; k < nseen; k++) if (seen_b[k] == ch) { dup = true; break; }
                if (!dup) {
                    kb_words_span(ch, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
                    extra_span_count++; seen_b[nseen++] = ch;
                }
            }
        }
    }
    option_count = 1;
    job = JOB_SCAN;
    while (job == JOB_SCAN) scan_step();  // finish_scan_and_score() emits + re-pushes the slot
}

bool kb_swap_lang_v4(const uint8_t *words, const uint8_t *bigrams, const uint8_t *bloom, kb_lang_t lang) {
    if (lang == active_lang) return true;
    if (!kb_words_open(words)) return false;
    kb_bigrams_open(bigrams);
    kb_words_set_bloom(bloom);
    active_lang = lang;
    job = JOB_IDLE;
    last_unfixed_len = 0;
    // v4.1: 2-slot retro -- the first pass re-fixes the last slot; if it fires, the previous
    // (now last) slot gets re-evaluated too on the next pass (chained via retro_pending).
    retro_pending = true;
    retro_pending_second = true;
    return true;
}

kb_lang_t kb_lang(void) { return active_lang; }
void kb_set_mode(kb_mode_t to) {
    if (to == KB_OFF && mode != KB_OFF) forget(false);
    mode = to;
}
kb_mode_t kb_mode(void) { return mode; }
bool kb_enabled(void) { return mode != KB_OFF; }
bool kb_fixing(void) { return job == JOB_SCAN; }
void kb_new_line(void) {
    if (mode != KB_OFF) forget(true);
    syntax_locked = false;  // v4.1: a fresh line is a clean slate
    retro_pending = retro_pending_second = false;
}

// v4.1 Syntax-Lock: code/CLI punctuation freezes autocorrect for the rest of the line
// (reset cleanly on Enter). camelCase identifiers and mid-word symbols lock too.
static bool is_syntax_char(char c) {
    return c == '/' || c == '\\' || c == ':' || c == '=' || c == '>' || c == '<' ||
           c == '|' || c == '&' || c == '$' || c == '_' || c == '{' || c == '}' ||
           c == '[' || c == ']' || c == '~' || c == '^' || c == '%' || c == '#' ||
           c == '@' || c == '+' || c == '*';
}

void kb_freeze(bool on) {
    if (on == hard_frozen) return;
    hard_frozen = on;
    if (on) {
        // Gaming/code/term bypass: cancel in-flight inference and discard every
        // queued correction before it can reach Core 0's HID replay queue.
        job = JOB_IDLE;
        lat_len = 0;
        lat_base_valid = false;
        retro_pending = false;
        retro_pending_second = false;
        output_head = 0;
        output_count = 0;
    } else {
        syntax_locked = false;
        forget(true);  // clean line state when the game/host lock lifts
    }
}

bool kb_frozen(void) { return hard_frozen; }

kb_verdict_t kb_key_char(char c, uint32_t now) {
    (void)now;
    if (mode == KB_OFF || hard_frozen) return KB_PASS;  // no learner, language model, or lattice work
    job = JOB_IDLE;
    ms_learn_char((uint8_t)c, now);
    if (is_syntax_char(c)) {  // Syntax-Lock: freeze the current token/line, reset on Enter
        syntax_locked = true;
        lat_reset();
        retro_pending = false;
        return KB_PASS;
    }
    if (syntax_locked) return KB_PASS;
    if (!known) {
        if (c == ' ') { line_length = 0; known = true; lat_reset(); }
        return KB_PASS;
    }
    line_append(c);
    last_char_at_ms = now;
    if (retro_pending) {
        retro_pending = false;
        if (known) {
            retro_fix_last_on_swap();  // after line_append: emitted diffs match the host cursor
            // v4.1 second slot: chain one more retro pass for the word before the last
            if (retro_pending_second) {
                retro_pending_second = false;
                retro_pending = true;  // re-arm: the next char (or this one's look()) re-runs it
            }
        }
    }
    if (is_fix_trigger(c) && line_length > 1 && ms_is_letter((uint8_t)line[line_length - 2])) {
        trigger_char = c;
        look();
    }
    return KB_PASS;
}

kb_verdict_t kb_key_backspace(uint32_t now) {
    (void)now;
    if (mode == KB_OFF || hard_frozen) return KB_PASS;
    job = JOB_IDLE;
    lat_reset();  // invalidate deferred lattice safely on any manual Backspace!
    if (syntax_locked) { ms_learn_flush_pending(); return KB_PASS; }
    if (!known || line_length == 0) { forget(false); return KB_PASS; }
    ms_learn_delete((uint8_t)line[line_length - 1], now);  // v4.1 edit-intent capture
    line_length--;
    if (last_unfixed_len > 0 && line_length <= last_unfixed_start) last_unfixed_erased = true;
    return KB_PASS;
}

kb_verdict_t kb_key_enter(uint32_t now) {
    (void)now;
    if (mode == KB_OFF || hard_frozen) return KB_PASS;
    syntax_locked = false;  // clean reset on Enter
    retro_pending = false;
    ms_learn_enter();
    ms_learn_flush_pending();
    forget(true);
    return KB_PASS;
}

kb_verdict_t kb_key_other(uint32_t now) {
    (void)now;
    if (mode == KB_OFF || hard_frozen) return KB_PASS;
    syntax_locked = true;  // Ctrl/Alt/Esc/Tab/arrows: freeze the current line, reset on Enter
    retro_pending = false;
    ms_learn_flush_pending();
    forget(false);
    return KB_PASS;
}

void kb_undo_last_fix(const char *orig_text, uint8_t fixed_len) {
    if (hard_frozen || !orig_text || !orig_text[0]) return;
    job = JOB_IDLE;
    lat_reset();
    {   // v4.1 learner: penalize the fix, boost the raw word in the dynamic user dictionary
        uint8_t ul = (uint8_t)strlen(orig_text);
        if (ul > 0 && is_fix_trigger(orig_text[ul - 1])) ul--;
        if (ul) ms_learn_on_undo(orig_text, ul);
    }
    uint8_t olen = (uint8_t)strlen(orig_text);
    uint8_t wlen = olen;
    if (wlen > 0 && is_fix_trigger(orig_text[wlen - 1])) wlen--;
    if (wlen > 0) {
        ignore_add(orig_text, wlen);
        // Ignore individual words inside a multi-word undo too
        uint8_t s = 0;
        for (uint8_t i = 0; i <= wlen; i++) {
            if (i == wlen || orig_text[i] == ' ') {
                if (i > s) ignore_add(orig_text + s, (uint8_t)(i - s));
                s = (uint8_t)(i + 1);
            }
        }
    }
    if (known && line_length >= fixed_len) {
        line_length = (uint16_t)(line_length - fixed_len);
        for (uint8_t i = 0; i < olen; i++) line_append(orig_text[i]);
    } else {
        forget(false);
    }
}

void kb_work(uint32_t now) {
    (void)now;
    if (mode == KB_OFF || !known || hard_frozen || syntax_locked) return;
    if (job == JOB_SCAN) scan_step();
}
