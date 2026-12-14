#include "keyboard.h"

#include <math.h>
#include <string.h>

#include "guard.h"
#include "model.h"
#include "secrets.h"
#include "symbols.h"
#include "words.h"

// The windows the model reads, as predict.py cuts them with rows.window: a suggestion looks ahead from the line in
// the room Student.rollout leaves, and a fix reads each word after the text before the typed one in the room
// Student.fix_candidates leaves for the longest word.
#define ROLL_ROOM (KB_CONTEXT - 1 - KB_MAX_ANSWER)
#define FIX_ROOM(longest) (KB_CONTEXT - 2 - (longest))
#define LINE 512        // characters of the current line remembered; a longer line keeps its last half
#define OUTPUTS 4
#define SCAN_BLOCKS 16  // MKW2 front-coded blocks read per kb_work call (very fast)
#define OPTIONS (KB_MAX_CANDIDATES + 1)  // the typed word, then its candidates

_Static_assert(KB_MAX_LISTED <= OPTIONS, "the listed completions of a word share the fixer's option buffer");

// What the model reads: the line typed since Enter, `line` as typed and `text` without '<' and '>' (as rows.window
// drops them). After a cursor key or a shortcut the line is not `known`: the cursor may sit inside a word the
// keyboard never saw, so it neither suggests nor fixes. The next space starts a known line that is `moved`: it starts
// at a word but not at the start of the text, so the model reads it without <s>. `cut` is true once the line has
// outgrown LINE and lost its start.
static char line[LINE], text[LINE];
static uint16_t line_length, text_length;
static bool known = true, moved, cut;
static kb_mode_t mode = KB_FIX_ONLY;
static kb_lang_t active_lang = KB_LANG_EN;
static char trigger_char = ' ';

// What the guard reads: the message typed since Enter, kept through cursor moves since it is still on screen. Keys
// typed after a move go on its end wherever the cursor went, so the guard reads all that was typed, never less.
// `run` is where the typing since the last cursor move starts: Backspace takes back only what the run typed.
// `secret_seen` keeps a secret found in the half a full message lets go.
static char message[LINE];
static uint16_t message_length, run;
static bool secret_seen;

// What the engine holds: <s> if `view_bos`, then text[view_start, view_end) with a run of spaces read as one space
// (the tokenizer folds them), and, when `have_next`, the scores after the last of them in `next`.
static bool view_bos, have_next;
static uint16_t view_start, view_end;
static float next[KB_SYMBOLS], ahead[KB_SYMBOLS];  // `ahead`: the scores during a look-ahead past the view
static float letters[26];

// The job in hand: a fix or a suggestion being worked out (one model step per call of kb_work; LISTING reads the
// word list for a suggestion before ROLLING), a suggestion shown on screen, or one that waits for Tab (Tab-only).
typedef enum { IDLE, FIXING, LISTING, ROLLING, SHOWN, WAITING } job_t;
static job_t job;
static uint8_t base;  // the engine's length when a look-ahead started
static bool tried;    // a suggestion was already worked out for the line as it is
static uint8_t accepted;  // characters a Tab-only accept typed, while a Backspace next would take them back
static uint32_t last_key, job_started;

// A suggestion: the greedy continuation so far, its chance, and the best prefix found. While `listing`, the rollout
// is still in the word the cursor was in, `word` so far, and writes it only toward one of the `listed_count` listed
// words that start like it, kept in `options`; `listed_over` says more than KB_MAX_LISTED did.
static char draft[KB_MAX_ANSWER + 1], best[KB_MAX_ANSWER + 1], word[KB_MAX_WORD];
static uint8_t draft_length, word_length, listed_count;
static float chance, best_value;
static bool listing, listed_over;

// A fix: the word as typed; the options, the typed word in lower case first and then the candidates in order; the
// log-probability of each with the space after it; and the walk that reads them sharing prefixes.
typedef enum { FIX_LOOK, FIX_SCAN, FIX_READ, FIX_SCORE } fix_phase_t;
static fix_phase_t phase;
static char typed[KB_MAX_WORD + 1], options[OPTIONS][KB_MAX_WORD + 1];
static uint8_t typed_length, option_length[OPTIONS], option_rank[OPTIONS], option_edits[OPTIONS], option_count, order[OPTIONS], walk, depth;
static float option_logp[OPTIONS];
static uint16_t word_start, scan_block, scan_end;  // word_start: where the typed word starts in `text`
static uint16_t accent_scan_block, accent_scan_end;
static uint16_t extra_span_start[3], extra_span_end[3];
static uint8_t extra_span_count, extra_span_idx;
static bool scanning_extra_first;
static bool confusable_fix, two_edit_fix, shortcut_fix, space_shift_fix, lookback_fix;

// Self-learning personal typo memory (32 slots in RAM: learns when user backspaces an unfixed word and retypes the fix)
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

// Saved ambiguous previous word for 2-word bidirectional lookback (e.g. "mny friend" -> "my friend", "phase ends" -> "phrase ends")
typedef struct {
    bool valid;
    bool confusable;
    uint16_t start;
    uint8_t typed_len;
    char typed[KB_MAX_WORD + 1];
    uint8_t cand_count;  // includes [0] = prev word lowercase, [1..cand_count-1] = top candidates
    uint8_t cand_len[4];
    char cand[4][KB_MAX_WORD + 1];
} lookback_t;
static lookback_t lb;

// Secondary buffer for edit-distance-2 / 3 fallback (only promoted if 1-edit finds 0 matches!)
#define MAX_TWO_EDIT 4
static char options2[MAX_TWO_EDIT][KB_MAX_WORD + 1];
static uint8_t option2_length[MAX_TWO_EDIT], option2_rank[MAX_TWO_EDIT], option2_edits[MAX_TWO_EDIT], option2_count;

// Silakka54 split column-staggered physical key coordinates: (hand 0=L/1=R, col 0..4, row 0..2)
typedef struct { uint8_t hand, col, row; } silakka_key_t;
static const silakka_key_t SILAKKA_KEYS[26] = {
    {0, 0, 1}, // a
    {0, 4, 2}, // b
    {0, 2, 2}, // c
    {0, 2, 1}, // d
    {0, 2, 0}, // e
    {0, 3, 1}, // f
    {0, 4, 1}, // g
    {1, 0, 1}, // h
    {1, 2, 0}, // i
    {1, 1, 1}, // j
    {1, 2, 1}, // k
    {1, 3, 1}, // l
    {1, 1, 2}, // m
    {1, 0, 2}, // n
    {1, 3, 0}, // o
    {1, 4, 0}, // p
    {0, 0, 0}, // q
    {0, 3, 0}, // r
    {0, 1, 1}, // s
    {0, 4, 0}, // t
    {1, 1, 0}, // u
    {0, 3, 2}, // v
    {0, 1, 0}, // w
    {0, 1, 2}, // x
    {1, 0, 0}, // y
    {0, 0, 2}, // z
};

// Manhattan-style Silakka54 key distance: 1=adjacent same-hand, 2=near same-hand, 4=far/cross-hand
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

// High-signal real-word confusable groups for contextual phrase fixing (EN and PT-BR).
#define KB_CONFUSABLE_MARGIN 4.8f
#define KB_CONFUSABLE_RUNNER_UP_GAP 1.0f
#define KB_ACCENT_WEIGHT -1.5f
#define KB_TWO_EDIT_WEIGHT -9.0f
#define KB_SPACE_SHIFT_WEIGHT -4.5f
#define KB_LOOKBACK_WEIGHT -5.5f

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

// PT-BR internal 1-byte escapes: á=\x80 à=\x81 â=\x82 ã=\x83 é=\x84 ê=\x85 í=\x86 ó=\x87 ô=\x88 õ=\x89 ú=\x8a ç=\x8b
static const char *const CONFUSABLE_PT[][5] = {
    {"porque", "por que", "por qu\x85", "porqu\x85", NULL},  // 4 porquês
    {"esta", "est\x80", NULL, NULL, NULL},                   // esta / está
    {"a", "h\x80", "\x81", NULL, NULL},                      // a / há / à
    {"e", "\x84", NULL, NULL, NULL},                         // e / é
    {"nos", "n\x87s", NULL, NULL, NULL},                     // nos / nós
    {"da", "d\x80", NULL, NULL, NULL},                       // da / dá
    {"por", "p\x88r", NULL, NULL, NULL},                     // por / pôr
    {"tem", "t\x85m", NULL, NULL, NULL},                     // tem / têm
    {"vem", "v\x85m", NULL, NULL, NULL},                     // vem / vêm
    {"pode", "p\x88""de", NULL, NULL, NULL},                 // pode / pôde
    {"de", "d\x85", NULL, NULL, NULL},                       // de / dê
    {"se", "s\x85", NULL, NULL, NULL},                       // se / sê
    {"mal", "mau", NULL, NULL, NULL},                        // mal / mau
    {"sera", "ser\x80", NULL, NULL, NULL},                   // sera / será
    {"pais", "pa\x86s", NULL, NULL, NULL},                   // pais / país
    {"ate", "at\x84", NULL, NULL, NULL},                     // ate / até
    {"duvida", "d\x8avida", NULL, NULL, NULL},               // duvida / dúvida
    {"publico", "p\x8a""blico", NULL, NULL, NULL},           // publico / público
    {"numero", "n\x8amero", NULL, NULL, NULL},               // numero / número
    {"comeco", "come\x8bo", NULL, NULL, NULL},               // comeco / começo
    {"preco", "pre\x8bo", NULL, NULL, NULL},                 // preco / preço
    {"servico", "servi\x8bo", NULL, NULL, NULL},             // servico / serviço
    {"historia", "hist\x87ria", NULL, NULL, NULL},           // historia / história
    {"familia", "fam\x86lia", NULL, NULL, NULL},             // familia / família
    {"musica", "m\x8asica", NULL, NULL, NULL},               // musica / música
    {"inicio", "in\x86""cio", NULL, NULL, NULL},             // inicio / início
    {"pratica", "pr\x80tica", NULL, NULL, NULL},             // pratica / prática
    {"critica", "cr\x86tica", NULL, NULL, NULL},             // critica / crítica
    {"politica", "pol\x86tica", NULL, NULL, NULL},           // politica / política
    {"tecnica", "t\x84""cnica", NULL, NULL, NULL},           // tecnica / técnica
    {"maquina", "m\x80quina", NULL, NULL, NULL},             // maquina / máquina
    {"fabrica", "f\x80""brica", NULL, NULL, NULL},           // fabrica / fábrica
    {"copia", "c\x87pia", NULL, NULL, NULL},                 // copia / cópia
};

// Check if the word immediately before `pos` in `text[]` is a masculine determiner ("o", "um", "esse", "este", "aquele", "meu", "seu").
static bool prev_is_pt_det(uint16_t pos) {
    if (pos < 2 || text[pos - 1] != ' ') return false;
    uint16_t end = (uint16_t)(pos - 1), s = end;
    while (s > 0 && text[s - 1] != ' ') s--;
    uint16_t len = (uint16_t)(end - s);
    static const char *const DETS[] = {"o", "um", "esse", "este", "aquele", "meu", "seu", "do", "no", "pelo"};
    for (uint8_t i = 0; i < sizeof(DETS) / sizeof(DETS[0]); i++) {
        if (strlen(DETS[i]) == len && memcmp(text + s, DETS[i], len) == 0) return true;
    }
    return false;
}

// Mandatory PT-BR shortcut expansions ("pq" -> exact right one of the 4 porquês!)
static bool load_pt_shortcut(void) {
    if (active_lang != KB_LANG_PT) return false;
    if (typed_length == 2 && options[0][0] == 'p' && options[0][1] == 'q') {
        option_count = 1;
        // 1) After article/determiner ("o pq", "um pq", "esse pq") -> ALWAYS noun "porquê"
        if (prev_is_pt_det(word_start)) {
            static const char PQ_NOUN[] = "porqu\x85";
            uint8_t wl = (uint8_t)strlen(PQ_NOUN);
            memcpy(options[1], PQ_NOUN, wl);
            option_length[1] = wl;
            option_count = 2;
            return true;
        }
        // 2) Before end-of-clause punctuation ("pq?", "pq!", "pq.", "pq,") -> ALWAYS "por quê"
        if (trigger_char != ' ') {
            static const char PQ_END[] = "por qu\x85";
            uint8_t wl = (uint8_t)strlen(PQ_END);
            memcpy(options[1], PQ_END, wl);
            option_length[1] = wl;
            option_count = 2;
            return true;
        }
        // 3) Mid-sentence ("pq ") -> let PT-BR transformer pick between "por que" vs "porque"
        static const char *const PORQUES[2] = {"por que", "porque"};
        for (uint8_t i = 0; i < 2; i++) {
            uint8_t wl = (uint8_t)strlen(PORQUES[i]);
            memcpy(options[option_count], PORQUES[i], wl);
            option_length[option_count] = wl;
            option_count++;
        }
        return true;
    }
    return false;
}

// Auto-capitalization: proper nouns / pronouns (0 ms cost; avoids shell commands at start of line).
typedef struct { const char *low; const char *cap; } cap_entry_t;

static const cap_entry_t PROPER_EN[] = {
    {"i", "I"}, {"i'm", "I'm"}, {"i'll", "I'll"}, {"i've", "I've"}, {"i'd", "I'd"},
    {"english", "English"}, {"portuguese", "Portuguese"}, {"brazil", "Brazil"}, {"brazilian", "Brazilian"},
    {"spanish", "Spanish"}, {"french", "French"}, {"german", "German"}, {"japanese", "Japanese"},
    {"monday", "Monday"}, {"tuesday", "Tuesday"}, {"wednesday", "Wednesday"}, {"thursday", "Thursday"},
    {"friday", "Friday"}, {"saturday", "Saturday"}, {"sunday", "Sunday"},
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

// True when `pos` in `text[]` starts a new sentence right after '.', '!', or '?' + space(s).
static bool is_after_sentence_punct(uint16_t pos) {
    if (pos < 2) return false;
    int i = (int)pos - 1;
    if (text[i] != ' ') return false;
    while (i >= 0 && text[i] == ' ') i--;
    if (i < 1) return false;
    char p = text[i];
    if (p != '.' && p != '!' && p != '?') return false;
    return ms_is_letter((uint8_t)text[i - 1]);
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
            if (strlen(w) == typed_length && memcmp(w, options[0], typed_length) == 0) {
                match = true;
                break;
            }
        }
        if (!match) continue;
        option_count = 1;
        for (uint8_t j = 0; j < 5 && groups[g][j]; j++) {
            const char *w = groups[g][j];
            uint8_t wl = (uint8_t)strlen(w);
            if (wl == typed_length && memcmp(w, options[0], typed_length) == 0) continue;
            if (option_count < OPTIONS && wl <= KB_MAX_WORD) {
                memcpy(options[option_count], w, wl);
                option_length[option_count] = wl;
                option_count++;
            }
        }
        return option_count > 1;
    }
    return false;
}

static bool holding;
static uint32_t held_at;

static kb_out_t outputs[OUTPUTS];
static uint8_t output_head, output_count;

__attribute__((weak)) void kb_trace(const char *event, const char *detail, int32_t a, int32_t b) {
    (void)event, (void)detail, (void)a, (void)b;
}

// Session ignore-list: words whose autocorrect fix the user undid via 1-tap Backspace.
#define MAX_IGNORED_WORDS 16
static char ignored_words[MAX_IGNORED_WORDS][KB_MAX_WORD + 1];
static uint8_t ignored_len[MAX_IGNORED_WORDS];
static uint8_t ignored_count = 0, ignored_next = 0;

static void ignore_add(const char *w, uint8_t len) {
    if (len == 0 || len > KB_MAX_WORD) return;
    char low[KB_MAX_WORD + 1];
    for (uint8_t i = 0; i < len; i++) low[i] = (char)ms_tolower((uint8_t)w[i]);
    // Also remove from personal_typos if user undid a learned typo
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

static bool is_ignored_word(const char *low, uint8_t len) {
    for (uint8_t i = 0; i < ignored_count; i++) {
        if (ignored_len[i] == len && memcmp(ignored_words[i], low, len) == 0) return true;
    }
    return false;
}

static void emit_ex(kb_out_kind_t kind, uint8_t count, const char *out_text, const char *orig_text) {
    if (output_count == OUTPUTS) return;  // cannot happen: at most three are queued at once
    kb_out_t *out = &outputs[(output_head + output_count++) % OUTPUTS];
    out->kind = kind, out->count = count;
    strncpy(out->text, out_text ? out_text : "", KB_MAX_TEXT);
    out->text[KB_MAX_TEXT] = 0;
    strncpy(out->orig, orig_text ? orig_text : "", KB_MAX_TEXT);
    out->orig[KB_MAX_TEXT] = 0;
}

static void emit(kb_out_kind_t kind, uint8_t count, const char *out_text) {
    emit_ex(kind, count, out_text, NULL);
}

bool kb_output(kb_out_t *out) {
    if (!output_count) return false;
    *out = outputs[output_head];
    output_head = (output_head + 1) % OUTPUTS, output_count--;
    return true;
}

static uint8_t symbol_of(char c) {
    return ms_symbol_of((uint8_t)c);
}

// --- The engine's view of the line.

// The tokens of text[from, to): a space right after a space is folded into it.
static uint8_t tokens(uint16_t from, uint16_t to) {
    uint8_t n = 0;
    for (uint16_t i = from; i < to; i++) n += !(text[i] == ' ' && i > from && text[i - 1] == ' ');
    return n;
}

static uint8_t held(void) {
    return (view_bos ? 1 : 0) + tokens(view_start, view_end);
}

static void hold_nothing(void) {
    ms_truncate(0);
    view_bos = have_next = false;
    view_start = view_end = 0;
}

// rows.window of text[0, end) in `room` symbols: <s> and all of it, all of it when it fills the room exactly, or
// its last `room` characters from the first word that starts among them.
static void window_of(uint16_t end, uint8_t room, bool *bos, uint16_t *start) {
    *bos = !cut && !moved && end + 1 <= room;
    *start = 0;
    if (end <= room) return;
    *start = end - room;
    for (uint16_t i = end - room; i < end; i++) {
        if (text[i] == ' ') {
            *start = i + 1;
            break;
        }
    }
}

uint8_t kb_light_top(uint8_t letter[3], float chance[3]) {
    uint8_t n = 0;
    for (uint8_t i = 0; i < 26; i++) {
        if (letters[i] <= 0) continue;
        uint8_t at = n < 3 ? n++ : 3;  // 3: below the third, dropped unless it climbs
        for (; at > 0 && letters[i] > chance[at - 1]; at--) {
            if (at < 3) letter[at] = letter[at - 1], chance[at] = chance[at - 1];
        }
        if (at < 3) letter[at] = i, chance[at] = letters[i];
    }
    return n;
}

static void trace_light(void) {
    uint8_t top[3];
    float chance[3];
    uint8_t n = kb_light_top(top, chance);
    char shown[4] = {0};
    for (uint8_t r = 0; r < n; r++) shown[r] = (char)('a' + top[r]);
    kb_trace("light", shown, n ? (int32_t)(100 * chance[0]) : 0, n > 1 ? (int32_t)(100 * chance[1]) : 0);
}

static void read_symbol(uint8_t symbol) {
    ms_step(symbol, next);
    have_next = true;
    if (view_end == text_length && text_length) {
        for (uint8_t i = 0; i < 26; i++) letters[i] = expf(next[KB_FIRST_LETTER + i]);
        trace_light();
    }
}

// One step toward the engine holding the window [<s>] text[start, end) with the scores after it. True when it
// already does, and no step was taken.
static bool reach(bool bos, uint16_t start, uint16_t end) {
    bool same = view_bos == bos && view_start == start;
    if (ms_length() && !(same && view_end <= end)) {
        if (same) {
            view_end = end;
            ms_truncate(held());
            have_next = false;
        } else {
            hold_nothing();
        }
    }
    if (!ms_length()) {
        view_bos = bos, view_start = view_end = start;
        if (bos) {
            read_symbol(KB_BOS);
            return false;
        }
    }
    while (view_end < end) {
        char c = text[view_end++];
        if (c == ' ' && view_end - 1 > view_start && text[view_end - 2] == ' ') continue;
        read_symbol(symbol_of(c));
        return false;
    }
    if (!have_next && ms_length()) {  // the scores after the last symbol were lost: read it again
        uint8_t last = view_end > view_start ? symbol_of(text[view_end - 1]) : KB_BOS;
        ms_truncate(ms_length() - 1);
        read_symbol(last);
        return false;
    }
    return true;
}

// Let the engine hold nothing past text[end].
static void drop_after(uint16_t end) {
    if (view_end <= end) return;
    if (view_start > end) {
        hold_nothing();
        return;
    }
    view_end = end;
    ms_truncate(held());
    have_next = false;
}

// --- The line.

// Keep the line's last half when it is full; the engine forgets its view.
static void shorten(void) {
    uint16_t drop = LINE / 2, drop_text = 0;
    for (uint16_t i = 0; i < drop; i++) drop_text += line[i] != '<' && line[i] != '>';
    memmove(line, line + drop, line_length - drop);
    memmove(text, text + drop_text, text_length - drop_text);
    line_length -= drop, text_length -= drop_text;
    cut = true;
    hold_nothing();
}

static void append(char c) {
    if (line_length == LINE) shorten();
    line[line_length++] = c;
    if (c != '<' && c != '>') text[text_length++] = c;
}

// Keep the message's last half when it is full, and any secret in the half it lets go.
static void message_append(char c) {
    if (message_length == LINE) {
        secret_seen |= kb_has_secret(message, message_length);
        memmove(message, message + LINE / 2, LINE / 2);
        message_length = LINE / 2;
        run = run > LINE / 2 ? run - LINE / 2 : 0;
    }
    message[message_length++] = c;
}

// A character on screen at the cursor, read by the model's line and the guard's message.
static void put(char c) {
    append(c);
    message_append(c);
}

static void clear_line(void) {
    line_length = text_length = 0;
    cut = false;
    job = IDLE;
    tried = false;
    accepted = 0;
    lb.valid = false;
    memset(letters, 0, sizeof letters);
    hold_nothing();
}

static void clear_message(void) {
    message_length = run = 0;
    secret_seen = false;
}

// Forget the line, and start a new one that is known (after Enter) or unknown (after a cursor move). Enter also
// starts a new message; a cursor move does not, since what was typed is still on screen.
static void forget(bool after_enter) {
    clear_line();
    known = after_enter;
    moved = false;
    if (after_enter) clear_message();
    kb_trace(after_enter ? "line-new" : "line-unknown", "", message_length, 0);
}

// A space after a cursor move: the known line starts after it.
static void start_after_move(void) {
    clear_line();
    known = moved = true;
    kb_trace("line-known", "", message_length, 0);
}

bool kb_open_lang(const uint8_t *packed_model, const uint8_t *packed_words, const uint8_t *packed_guard, kb_lang_t lang) {
    if (!ms_open(packed_model) || !kb_words_open(packed_words) || !kb_guard_open(packed_guard)) return false;
    active_lang = lang;
    output_head = output_count = 0;
    holding = false;
    mode = KB_FIX_ONLY;
    forget(true);
    return true;
}

bool kb_open(const uint8_t *packed_model, const uint8_t *packed_words, const uint8_t *packed_guard) {
    return kb_open_lang(packed_model, packed_words, packed_guard, KB_LANG_EN);
}

bool kb_swap_lang(const uint8_t *packed_model, const uint8_t *packed_words, kb_lang_t lang) {
    if (lang == active_lang) return true;
    if (!ms_open(packed_model) || !kb_words_open(packed_words)) return false;
    active_lang = lang;
    job = IDLE;
    tried = false;
    accepted = 0;
    lb.valid = false;
    last_unfixed_len = 0;
    hold_nothing();
    return true;
}

void kb_set_bigrams(const uint8_t *packed_bigrams) {
    kb_bigrams_open(packed_bigrams);
}

void kb_set_bloom(const uint8_t *packed_bloom) {
    kb_words_set_bloom(packed_bloom);
}

kb_lang_t kb_lang(void) {
    return active_lang;
}

void kb_new_line(void) {
    if (mode != KB_OFF) forget(true);
}

bool kb_enabled(void) {
    return mode != KB_OFF;
}

bool kb_fixing(void) {
    return job == FIXING;
}

bool kb_showing(void) {
    return job == SHOWN;
}

bool kb_offering(void) {
    return job == SHOWN || job == WAITING;
}

bool kb_holding(void) {
    return holding;
}

void kb_light(float out[26]) {
    memcpy(out, letters, sizeof letters);
}

// --- Keys.

// Stop a fix or a suggestion being worked out: the engine forgets any look-ahead.
static void abandon(void) {
    if (job != FIXING && job != LISTING && job != ROLLING) return;  // one shown is left for drop_shown()
    ms_truncate(held());
    job = IDLE;
}

// A suggestion on screen goes away: removed by the keyboard, or already replaced by what the user did. One that
// waits for Tab is only forgotten.
static void drop_shown(bool remove) {
    if (job != SHOWN && job != WAITING) return;
    if (remove && job == SHOWN) emit(KB_OUT_BACKSPACE, 1, 0);
    job = IDLE;
}

// A fix or a suggestion being worked out goes on (a suggestion appears as the new mode shows it); one already shown
// or waiting is taken back, and the line may be suggested for again. Off forgets everything: keys pass unseen.
void kb_set_mode(kb_mode_t to) {
    if (to != mode) drop_shown(true), tried = false, accepted = 0;
    if (to == KB_OFF && mode != KB_OFF) {
        abandon();
        forget(false);
        clear_message();
        holding = false;
    }
    mode = to;
    kb_trace("mode", to == KB_OFF ? "off" : to == KB_FIX_ONLY ? "fix" : to == KB_TAB_ONLY ? "tab" : "ghost", 0, 0);
}

kb_mode_t kb_mode(void) {
    return mode;
}

static void note_key(uint32_t now) {
    last_key = now;
    tried = false;
    accepted = 0;
    holding = false;
    abandon();
}

static bool is_fix_trigger(char c) {
    return c == ' ' || c == '.' || c == ',' || c == '!' || c == '?' || c == ';' || c == ':';
}

void kb_undo_last_fix(const char *orig_text, uint8_t fixed_len) {
    if (!orig_text || !orig_text[0]) return;
    abandon();
    lb.valid = false;
    uint8_t olen = (uint8_t)strlen(orig_text);
    uint8_t wlen = olen;
    if (wlen > 0 && is_fix_trigger(orig_text[wlen - 1])) wlen--;
    if (wlen > 0) {
        ignore_add(orig_text, wlen);
        for (uint8_t i = 0; i < wlen; i++) {
            if (orig_text[i] == ' ') {
                if (i > 0) ignore_add(orig_text, i);
                if (i + 1 < wlen) ignore_add(orig_text + i + 1, (uint8_t)(wlen - i - 1));
                break;
            }
        }
    }
    if (known && line_length >= fixed_len && text_length >= fixed_len) {
        line_length -= fixed_len;
        if (message_length >= fixed_len) message_length -= fixed_len;
        text_length -= fixed_len;
        drop_after(text_length);
        for (uint8_t i = 0; i < olen; i++) put(orig_text[i]);
        tried = true;
    } else {
        forget(false);
    }
}

kb_verdict_t kb_key_char(char c, uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    note_key(now);
    drop_shown(false);  // the typed key replaces the selected suggestion on screen
    message_append(c);
    if (!known) {
        if (c == ' ') start_after_move();
        return KB_PASS;
    }
    if (moved && line_length == 0 && c == ' ') return KB_PASS;  // a moved line starts at a word, as windows do
    append(c);
    if (is_fix_trigger(c) && line_length > 1 && ms_is_letter((uint8_t)line[line_length - 2])) {
        trigger_char = c;
        job = FIXING;
        phase = FIX_LOOK;
        job_started = now;
    }
    return KB_PASS;
}

// The character before the cursor is deleted.
static void take_back(void) {
    lb.valid = false;
    if (message_length > run) message_length--;
    if (!known || line_length == 0) {
        forget(false);  // it reached back into text the keyboard did not see typed
        return;
    }
    char gone = line[--line_length];
    if (gone != '<' && gone != '>') text_length--;
    // Detect user erasing the entire unfixed word so we can learn their manual correction!
    if (last_unfixed_len > 0 && text_length <= last_unfixed_start) {
        last_unfixed_erased = true;
    }
    if (cut && text_length < KB_CONTEXT) {
        forget(false);  // the window would reach into the start the line lost
        return;
    }
    drop_after(text_length);
}

kb_verdict_t kb_key_backspace(uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    uint8_t undo = now - last_key < KB_UNDO_MS ? accepted : 0;
    note_key(now);
    if (job == SHOWN) {  // Backspace deletes the selected suggestion; the line is as it was
        job = IDLE;
        return KB_PASS;
    }
    drop_shown(false);  // one waiting for Tab is not on screen: Backspace deletes what was typed
    if (undo) {  // the whole Tab-only accept goes, and the line is not suggested for again
        emit(KB_OUT_BACKSPACE, undo, 0);
        while (undo--) take_back();
        tried = true;
        return KB_SWALLOW;
    }
    take_back();
    return KB_PASS;
}

kb_verdict_t kb_key_tab(uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    if (job == SHOWN || job == WAITING) {  // accept: the cursor goes to the suggestion's end, typing it if waiting
        if (job == SHOWN) {
            emit(KB_OUT_RIGHT, 1, 0);
        } else {
            emit(KB_OUT_TEXT, 0, best);
        }
        bool waiting = job == WAITING;
        uint8_t length = 0;
        for (; best[length]; length++) put(best[length]);
        job = IDLE;
        note_key(now);
        if (waiting) accepted = length;
        return KB_SWALLOW;
    }
    return kb_key_other(now);
}

// The guard at an Enter that may send: true when it holds the message (once).
static bool holds_at_enter(uint32_t now) {
    abandon();
    drop_shown(true);
    if (mode == KB_FIX_ONLY) {
        holding = false;
        return false;
    }
    bool again = holding && now - held_at < KB_HOLD_MS;
    holding = false;
    bool secret = secret_seen || kb_has_secret(message, message_length);
    float score = message_length ? kb_guard_score(message, message_length) : 0;
    if (!again && (secret || kb_guard_abusive(score))) {
        holding = true, held_at = now, last_key = now;
        kb_trace("hold", secret ? "secret" : "abuse", (int32_t)(100 * score), known);
        return true;
    }
    kb_trace(again ? "send-anyway" : "send", "", (int32_t)(100 * score), known);
    return false;
}

kb_verdict_t kb_key_enter(uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    if (holds_at_enter(now)) return KB_SWALLOW;
    forget(true);
    last_key = now;
    return KB_PASS;
}

kb_verdict_t kb_key_enter_modified(uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    if (holds_at_enter(now)) return KB_SWALLOW;
    return kb_key_other(now);
}

kb_verdict_t kb_key_other(uint32_t now) {
    if (mode == KB_OFF) return KB_PASS;
    note_key(now);
    drop_shown(true);
    forget(false);
    run = message_length;
    return KB_PASS;
}

// --- Suggesting (Student.rollout and choose_completion).

// Silent at the start of a sentence: the student cannot know the capital that comes next.
static bool may_suggest(void) {
    if (!known || mode == KB_FIX_ONLY) return false;
    int i = line_length - 1;
    while (i >= 0 && line[i] == ' ') i--;
    if (i < 0) return false;
    return !(line[line_length - 1] == ' ' && (line[i] == '.' || line[i] == '?' || line[i] == '!'));
}

// The character a suggestion writes for `symbol`: a letter, a space, an apostrophe or a mark the student writes;
// 0 for a symbol that ends the suggestion (end of text, a control, <unk>, a digit).
static char char_of(uint8_t symbol) {
    if (symbol >= KB_FIRST_LETTER && symbol < KB_FIRST_LETTER + 26) return (char)('a' + symbol - KB_FIRST_LETTER);
    static const char MARKS[] = " '.,?!-";
    for (uint8_t i = 0; MARKS[i]; i++) {
        if (symbol == KB_SYMBOL_OF[MARKS[i] - 32]) return MARKS[i];
    }
    return 0;
}

static bool in_word(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '\'';
}

static void start_rolling(void) {
    memcpy(ahead, next, sizeof next);
    job = ROLLING;
}

// Show the best prefix found, if any beat silence, and forget the look-ahead.
static void finish_rolling(uint32_t now) {
    ms_truncate(base);
    job = IDLE;
    kb_trace(best[0] ? "suggest" : "silent", best, (int32_t)(100 * best_value), (int32_t)(now - job_started));
    if (best[0] && mode == KB_TAB_ONLY) {
        job = WAITING;
    } else if (best[0]) {
        emit(KB_OUT_TEXT, 0, best);
        emit(KB_OUT_SELECT_BACK, (uint8_t)strlen(best), 0);
        job = SHOWN;
    }
}

// predict.word_in_progress and listed_completions: the word the cursor is in, and the listed words that start
// like it, read a few blocks of the list per call. With none the keyboard stays silent; with more than
// KB_MAX_LISTED the rollout runs free.
static void start_listing(uint32_t now) {
    job_started = last_key;
    tried = true;
    base = ms_length();
    draft_length = 0, best[0] = 0;
    chance = 1, best_value = KB_MIN_GAIN;
    listing = false;
    uint16_t from = text_length;
    while (from > 0 && in_word(text[from - 1])) from--;
    while (from < text_length && text[from] == '\'') from++;  // an opening quote is not part of the word
    if (!KB_LISTED_WORDS || from == text_length) {
        start_rolling();
        return;
    }
    if (text_length - from > KB_MAX_WORD) {  // no listed word is this long
        finish_rolling(now);
        return;
    }
    word_length = (uint8_t)(text_length - from);
    for (uint8_t i = 0; i < word_length; i++) {
        char c = text[from + i];
        word[i] = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    }
    listed_count = 0, listed_over = false;
    kb_words_span(word[0], &scan_block, &scan_end);
    job = LISTING;
}

static void consider_listed(const char *listed, uint8_t length, uint8_t rank) {
    (void)rank;
    if (length < word_length || memcmp(listed, word, word_length)) return;
    if (listed_count == KB_MAX_LISTED) {
        listed_over = true;
        return;
    }
    memcpy(options[listed_count], listed, length);
    option_length[listed_count++] = length;
}

static void list_step(uint32_t now) {
    for (uint8_t n = 0; n < SCAN_BLOCKS && scan_block < scan_end; n++) {
        kb_words_read_block(scan_block++, consider_listed);
    }
    if (scan_block < scan_end) return;
    if (!listed_count) {
        finish_rolling(now);
        return;
    }
    listing = !listed_over;
    start_rolling();
}

// Whether `symbol` keeps a listed word reachable after `word`: a letter one of them continues with, or anything
// that ends a word once `word` is one of them.
static bool keeps_listed(uint8_t symbol) {
    char c = char_of(symbol);
    bool letter = c && in_word(c);
    for (uint8_t i = 0; i < listed_count; i++) {
        uint8_t length = option_length[i];
        if (length < word_length || memcmp(options[i], word, word_length)) continue;
        if (letter ? length > word_length && options[i][word_length] == c : length == word_length) return true;
    }
    return false;
}

// One step of the greedy rollout: the likeliest next symbol settles whether the draft so far ends a word, then
// either ends the rollout or extends the draft. A prefix is worth its chance (the product of each symbol's
// probability, renormalised over the symbols the list allows while `listing`) times its length less one, minus the
// chance it is wrong times the penalty.
static void roll_step(uint32_t now) {
    uint8_t pick = KB_SYMBOLS;
    float allowed = 0;
    for (uint8_t s = 0; s < KB_SYMBOLS; s++) {
        if (listing && !keeps_listed(s)) continue;
        if (listing) allowed += expf(ahead[s]);
        if (pick == KB_SYMBOLS || ahead[s] > ahead[pick]) pick = s;
    }
    char c = char_of(pick);
    if (draft_length && (!KB_WHOLE_WORDS || !in_word(draft[draft_length - 1]) || !in_word(c))) {
        float value = chance * (draft_length - 1) - (1 - chance) * KB_PENALTY;
        if (value > best_value) best_value = value, memcpy(best, draft, draft_length), best[draft_length] = 0;
    }
    if (!c || draft_length == KB_MAX_ANSWER) {
        finish_rolling(now);
        return;
    }
    chance *= listing ? expf(ahead[pick]) / allowed : expf(ahead[pick]);
    draft[draft_length++] = c;
    if (listing && in_word(c)) {
        word[word_length++] = c;
    } else {
        listing = false;  // the word in progress has ended; the rest runs free
    }
    ms_step(pick, ahead);
}

// --- Fixing (Student.fix_candidates and choose_fix).

static int compare(const char *a, uint8_t a_length, const char *b, uint8_t b_length) {
    int found = memcmp(a, b, a_length < b_length ? a_length : b_length);
    return found ? found : (int)a_length - (int)b_length;
}

// Check if candidate differs from typed word ONLY by Portuguese accents/cedilla (0 ASCII edits!).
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

// Whether `word` is one deletion, insertion, substitution or swap away from `low` (accent-stripped in PT-BR!).
static bool one_edit_stripped(const char *low, uint8_t n, const char *word, uint8_t length, bool strip) {
    uint8_t at = 0, shorter = n < length ? n : length;
    while (at < shorter) {
        uint8_t a = strip ? ms_strip_accent((uint8_t)low[at]) : (uint8_t)low[at];
        uint8_t b = strip ? ms_strip_accent((uint8_t)word[at]) : (uint8_t)word[at];
        if (a != b) break;
        at++;
    }
    // Helper macro to compare tails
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

// Fast banded Damerau-Levenshtein distance up to max_k (2 or 3). Returns 0..max_k, or 99 if > max_k.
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

static void insert_opt2(const char *word, uint8_t length, uint8_t rank, uint8_t edits) {
    // Strongly prefer fewer edits (2-edit ALWAYS beats 3-edit!), then higher corpus frequency rank!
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
        // Extra first-letter spans (typed[1] transposition/insertion + Silakka54 neighbor keys): 1-edit ONLY!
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

    bool is_acc = pt && accent_only_match(options[0], option_length[0], word, length);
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

    // Edit-distance-2 (words >= 5) and edit-distance-3 (words >= 7, common words) fallback!
    if (option_count == 1 && option_length[0] >= 5 && length >= 4) {
        uint8_t max_k = (option_length[0] >= 7 && length >= 6 && rank >= 45) ? 3 : 2;
        uint8_t d = dl_distance(options[0], option_length[0], word, length, max_k, pt);
        if (d == 2 || d == 3) {
            insert_opt2(word, length, rank, d);
        }
    }
}

static bool touches(uint8_t a, uint8_t b) {
    return silakka_key_dist(a, b) <= 1;
}

static float slip_weight_of(const char *meant, uint8_t m) {
    if (space_shift_fix) return KB_SPACE_SHIFT_WEIGHT;
    if (lookback_fix) return KB_LOOKBACK_WEIGHT;
    if (two_edit_fix) return (option_length[0] >= 8) ? -7.5f : KB_TWO_EDIT_WEIGHT;
    if (active_lang == KB_LANG_PT && accent_only_match(options[0], option_length[0], meant, m)) {
        return KB_ACCENT_WEIGHT;
    }
    bool strip = (active_lang == KB_LANG_PT);
    const char *low = options[0];
    uint8_t t = option_length[0], at = 0, shorter = m < t ? m : t;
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
            return KB_SLIP_WEIGHT[touches((uint8_t)meant[at], (uint8_t)low[at]) ? KB_NEAR_KEY : KB_FAR_KEY];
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
    bool near = (at && touches((uint8_t)low[at - 1], extra)) || (at + 1 < t && touches((uint8_t)low[at + 1], extra));
    return KB_SLIP_WEIGHT[near ? KB_EXTRA_NEAR : KB_EXTRA_FAR];
}

static void emit_cap_only(const char *fixed_word, uint8_t length) {
    char fixed[KB_MAX_TEXT + 1], orig[KB_MAX_TEXT + 1];
    memcpy(fixed, fixed_word, length);
    fixed[length] = trigger_char;
    fixed[length + 1] = 0;
    memcpy(orig, typed, typed_length);
    orig[typed_length] = trigger_char;
    orig[typed_length + 1] = 0;
    emit(KB_OUT_BACKSPACE, typed_length + 1, 0);
    emit_ex(KB_OUT_TEXT, 0, fixed, orig);
    line_length -= typed_length + 1;
    message_length -= typed_length + 1;
    text_length = word_start;
    drop_after(word_start);
    for (uint8_t i = 0; fixed[i]; i++) put(fixed[i]);
    tried = false;
}

// Instant 0ms auto-capitalization for proper nouns ("i"->"I", "portuguese"->"Portuguese", "brasil"->"Brasil")
// and sentence-start words after '.', '!', '?' + space.
static bool maybe_auto_cap_inplace(void) {
    char capped[KB_MAX_WORD + 1];
    memcpy(capped, typed, typed_length);
    bool changed = false;

    bool all_lower = true;
    for (uint8_t i = 0; i < typed_length; i++) {
        if (ms_is_upper((uint8_t)typed[i])) {
            all_lower = false;
            break;
        }
    }
    if (!all_lower) return false;

    if (proper_cap_lookup(options[0], typed_length, capped)) {
        changed = (memcmp(capped, typed, typed_length) != 0);
    } else if (is_after_sentence_punct(word_start)) {
        capped[0] = (char)ms_toupper((uint8_t)capped[0]);
        changed = (capped[0] != typed[0]);
    }
    if (!changed) return false;
    emit_cap_only(capped, typed_length);
    return true;
}

// Helper: find previous word immediately before `from` (separated by a single space).
static bool find_prev_word(uint16_t from, uint16_t *pstart, uint8_t *plen, char *pbuf, char *plow) {
    if (from < 2 || line[from - 1] != ' ') return false;
    uint16_t pend = (uint16_t)(from - 1);
    uint16_t ps = pend;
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

static void add_option_unique(const char *s, uint8_t len) {
    if (option_count >= OPTIONS || len == 0 || len > KB_MAX_WORD) return;
    for (uint8_t i = 0; i < option_count; i++) {
        if (option_length[i] == len && memcmp(options[i], s, len) == 0) return;
    }
    memcpy(options[option_count], s, len);
    option_length[option_count] = len;
    option_count++;
}

// Space-shift & merge fixer across (prev_word, cur_word):
// catches "als o"->"also", "finishe d"->"finished", "reall ygreat"->"really great", "me uamigo"->"meu amigo", "tud obem"->"tudo bem".
static bool try_space_shift(uint16_t from, bool cur_in_dict) {
    uint16_t pstart;
    uint8_t plen;
    char pbuf[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
    if (!find_prev_word(from, &pstart, &plen, pbuf, plow)) return false;
    uint8_t total = (uint8_t)(plen + 1 + typed_length);
    if (total > KB_MAX_WORD) return false;

    bool prev_in_dict = kb_words_has(plow, plen);
    // Only check space-shift if at least one half is unknown, OR cur is a single orphan letter
    if (prev_in_dict && cur_in_dict && typed_length > 1) return false;

    char tmp[KB_MAX_WORD + 2];
    uint8_t saved_count = 1;
    char cand[4][KB_MAX_WORD + 1];
    uint8_t cand_l[4];
    uint8_t ncand = 0;

    // 1) Merge: prev + cur ("als o" -> "also", "finishe d" -> "finished", "a rea" -> "area" + confusable "are"!)
    uint8_t mlen = (uint8_t)(plen + typed_length);
    if (mlen <= KB_MAX_WORD) {
        memcpy(tmp, plow, plen);
        memcpy(tmp + plen, options[0], typed_length);
        if (kb_words_has(tmp, mlen) && ncand < 4) {
            memcpy(cand[ncand], tmp, mlen);
            cand_l[ncand++] = mlen;
            // Also include confusable siblings of merged word (e.g. "there a rea" -> "area" -> also consider "are"!)
            if (active_lang == KB_LANG_EN && mlen == 4 && memcmp(tmp, "area", 4) == 0 && ncand < 4) {
                memcpy(cand[ncand], "are", 3);
                cand_l[ncand++] = 3;
            }
        }
    }

    // 2) Shift space RIGHT by 1: (prev + cur[0]) + " " + cur[1:] ("reall ygreat" -> "really great", "me uamigo" -> "meu amigo")
    if (typed_length >= 2 && plen + 1 <= KB_MAX_WORD) {
        memcpy(tmp, plow, plen);
        tmp[plen] = options[0][0];
        if (kb_words_has(tmp, (uint8_t)(plen + 1)) && kb_words_has(options[0] + 1, (uint8_t)(typed_length - 1)) && ncand < 4) {
            memcpy(cand[ncand], tmp, plen + 1);
            cand[ncand][plen + 1] = ' ';
            memcpy(cand[ncand] + plen + 2, options[0] + 1, typed_length - 1);
            cand_l[ncand++] = total;
        }
    }

    // 3) Shift space LEFT by 1: prev[:-1] + " " + (prev[-1] + cur) ("tud obem" -> "tudo bem", "thei rhouse" -> "their house")
    if (plen >= 2 && typed_length + 1 <= KB_MAX_WORD) {
        tmp[0] = plow[plen - 1];
        memcpy(tmp + 1, options[0], typed_length);
        if (kb_words_has(plow, (uint8_t)(plen - 1)) && kb_words_has(tmp, (uint8_t)(typed_length + 1)) && ncand < 4) {
            memcpy(cand[ncand], plow, plen - 1);
            cand[ncand][plen - 1] = ' ';
            memcpy(cand[ncand] + plen, tmp, typed_length + 1);
            cand_l[ncand++] = total;
        }
    }

    // 4) Dropped extra leading char matching end of prev word ("tudo obem" -> "tudo bem")
    if (!cur_in_dict && prev_in_dict && typed_length >= 3 && options[0][0] == plow[plen - 1] &&
        kb_words_has(options[0] + 1, (uint8_t)(typed_length - 1)) && ncand < 4) {
        memcpy(cand[ncand], plow, plen);
        cand[ncand][plen] = ' ';
        memcpy(cand[ncand] + plen + 1, options[0] + 1, typed_length - 1);
        cand_l[ncand++] = (uint8_t)(total - 1);
    }

    if (ncand == 0) return false;

    // Build 2-word options[0..ncand] spanning prev_word + ' ' + cur_word
    char cur_typed[KB_MAX_WORD + 1], cur_low[KB_MAX_WORD + 1];
    uint8_t cur_len = typed_length;
    memcpy(cur_typed, typed, cur_len);
    memcpy(cur_low, options[0], cur_len);

    memcpy(typed, pbuf, plen);
    typed[plen] = ' ';
    memcpy(typed + plen + 1, cur_typed, cur_len);
    typed_length = total;

    memcpy(options[0], plow, plen);
    options[0][plen] = ' ';
    memcpy(options[0] + plen + 1, cur_low, cur_len);
    option_length[0] = total;

    option_count = saved_count;
    for (uint8_t i = 0; i < ncand; i++) add_option_unique(cand[i], cand_l[i]);
    if (option_count <= 1) return false;

    word_start = (uint16_t)(word_start - (plen + 1));
    space_shift_fix = true;
    confusable_fix = false;
    shortcut_fix = false;
    lookback_fix = false;
    lb.valid = false;
    job = FIXING;
    phase = FIX_READ;
    return true;
}

// 2-word bidirectional lookback: when prev word was ambiguous ("mny", "phase", "tough", "mas", "esta")
// and current word is valid, re-score (prev_cand + " " + cur_word) using right-hand context!
static bool try_lookback(void) {
    if (!lb.valid || lb.cand_count <= 1) return false;
    if ((uint16_t)(lb.start + lb.typed_len + 1) != word_start) {
        lb.valid = false;
        return false;
    }
    uint8_t cur_len = typed_length;
    uint8_t total = (uint8_t)(lb.typed_len + 1 + cur_len);
    if (total > KB_MAX_WORD) {
        lb.valid = false;
        return false;
    }
    // Check that all expanded candidates fit in KB_MAX_WORD
    char cur_typed[KB_MAX_WORD + 1], cur_low[KB_MAX_WORD + 1];
    memcpy(cur_typed, typed, cur_len);
    memcpy(cur_low, options[0], cur_len);

    option_count = 0;
    for (uint8_t i = 0; i < lb.cand_count; i++) {
        uint8_t cl = (uint8_t)(lb.cand_len[i] + 1 + cur_len);
        if (cl > KB_MAX_WORD) continue;
        memcpy(options[option_count], lb.cand[i], lb.cand_len[i]);
        options[option_count][lb.cand_len[i]] = ' ';
        memcpy(options[option_count] + lb.cand_len[i] + 1, cur_low, cur_len);
        option_length[option_count] = cl;
        option_count++;
    }
    if (option_count <= 1) {
        lb.valid = false;
        return false;
    }

    memcpy(typed, lb.typed, lb.typed_len);
    typed[lb.typed_len] = ' ';
    memcpy(typed + lb.typed_len + 1, cur_typed, cur_len);
    typed_length = total;
    word_start = lb.start;

    confusable_fix = lb.confusable;
    lookback_fix = true;
    space_shift_fix = false;
    shortcut_fix = false;
    lb.valid = false;
    job = FIXING;
    phase = FIX_READ;
    return true;
}

static void fix_to(uint8_t chosen);

// The typed word: listed, or not all letters, needs no fix; otherwise find the blocks its candidates are in.
static void look(void) {
    uint16_t end = line_length - 1, from = end;
    while (from > 0 && !is_fix_trigger(line[from - 1])) from--;
    job = IDLE;
    if (end - from == 0 || end - from > KB_MAX_WORD + 1) {
        lb.valid = false;
        return;
    }
    typed_length = (uint8_t)(end - from);
    for (uint8_t i = 0; i < typed_length; i++) {
        uint8_t c = (uint8_t)(typed[i] = line[from + i]);
        if (!ms_is_letter(c) && !(c == '\'' && i > 0 && i + 1 < typed_length)) {
            lb.valid = false;
            return;
        }
        options[0][i] = (char)ms_tolower(c);
    }
    option_length[0] = typed_length;
    word_start = text_length - 1 - typed_length;
    two_edit_fix = false;
    shortcut_fix = false;
    space_shift_fix = false;
    lookback_fix = false;
    confusable_fix = false;
    option2_count = 0;

    // 0) Never re-correct a word the user explicitly undid in this session!
    if (is_ignored_word(options[0], typed_length)) {
        lb.valid = false;
        return;
    }

    // 0.5) Personal self-learned typo memory (instant 0.05ms fix!)
    {
        char learned[16];
        uint8_t llen = 0;
        if (personal_lookup(options[0], typed_length, learned, &llen)) {
            memcpy(options[1], learned, llen);
            option_length[1] = llen;
            option_count = 2;
            lb.valid = false;
            last_unfixed_len = 0;
            fix_to(1);
            return;
        }
    }

    // 1) Mandatory PT-BR shortcut expansion ("pq" -> best of the 4 porquês, even at word_start == 0!)
    if (load_pt_shortcut()) {
        shortcut_fix = true;
        lb.valid = false;
        job = FIXING;
        phase = FIX_READ;
        return;
    }

    bool cur_in_dict = kb_words_has(options[0], typed_length);

    // Self-learning: if user just erased an unfixed word at this exact position and typed a valid word within 3 edits!
    if (cur_in_dict && last_unfixed_erased && last_unfixed_len >= 3 && word_start == last_unfixed_start) {
        uint8_t d = dl_distance(last_unfixed, last_unfixed_len, options[0], typed_length, 3, active_lang == KB_LANG_PT);
        if (d >= 1 && d <= 3) {
            personal_learn(last_unfixed, last_unfixed_len, options[0], typed_length);
        }
        last_unfixed_len = 0;
        last_unfixed_erased = false;
    } else if (cur_in_dict) {
        last_unfixed_len = 0;
        last_unfixed_erased = false;
    }

    // 2) Space-shift / merge check across (prev_word, cur_word) when either half is broken or orphan 1-letter
    if (try_space_shift(from, cur_in_dict)) return;

    if (cur_in_dict) {
        // 3) Real word: if previous word was ambiguous/confusable, try 2-word bidirectional lookback first!
        if (try_lookback()) return;
        lb.valid = false;

        // 4) Check single-word contextual confusable group (even at start if followed by '?'/'!'/'.' for porque?)
        if ((word_start > 0 || trigger_char != ' ') && load_confusables()) {
            confusable_fix = true;
            job = FIXING;
            phase = FIX_READ;
            return;
        }

        // 5) Instant 0ms auto-capitalization (proper nouns + sentence start)
        maybe_auto_cap_inplace();
        return;
    }

    // Unknown word: single-word typo scan (clear stale lookback)
    lb.valid = false;
    uint8_t first_ascii = ms_strip_accent((uint8_t)options[0][0]);
    kb_words_span(first_ascii, &scan_block, &scan_end);
    if (active_lang == KB_LANG_PT && (first_ascii == 'a' || first_ascii == 'e' || first_ascii == 'i' ||
                                      first_ascii == 'o' || first_ascii == 'u' || first_ascii == 'c')) {
        kb_words_accent_span(&accent_scan_block, &accent_scan_end);
    } else {
        accent_scan_block = accent_scan_end = 0;
    }

    // Extra first-letter spans: typed[1] bucket (catches "nad"->"and", "htere"->"there", "ot"->"to")
    // + up to 2 Silakka54 adjacent-key buckets (catches "bome"->"come", "fhe"->"the")!
    extra_span_count = 0;
    extra_span_idx = 0;
    scanning_extra_first = false;
    uint8_t seen_b[4] = {first_ascii, 0, 0, 0};
    uint8_t nseen = 1;
    if (typed_length >= 2) {
        uint8_t second = ms_strip_accent((uint8_t)options[0][1]);
        if (second >= 'a' && second <= 'z' && second != first_ascii) {
            kb_words_span(second, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
            extra_span_count++;
            seen_b[nseen++] = second;
        }
    }
    if (first_ascii >= 'a' && first_ascii <= 'z') {
        for (uint8_t ch = 'a'; ch <= 'z' && extra_span_count < 3; ch++) {
            if (silakka_key_dist(first_ascii, ch) == 1) {
                bool dup = false;
                for (uint8_t k = 0; k < nseen; k++) if (seen_b[k] == ch) { dup = true; break; }
                if (!dup) {
                    kb_words_span(ch, &extra_span_start[extra_span_count], &extra_span_end[extra_span_count]);
                    extra_span_count++;
                    seen_b[nseen++] = ch;
                }
            }
        }
    }

    option_count = 1;
    job = FIXING;
    phase = FIX_SCAN;
}

#define MAX_SCORE_CANDIDATES 4

// Compute fast Flash unigram + bigram + Silakka54 edit score for ranking & <2ms fast-path.
static int16_t fast_cand_score(uint8_t idx, const char *prev_w, uint8_t prev_l) {
    int16_t sc = (int16_t)option_rank[idx];
    if (prev_l > 0) {
        uint8_t bg = kb_bigram_score(prev_w, prev_l, options[idx], option_length[idx]);
        sc += (int16_t)(bg >> 1);  // up to +127 bigram boost!
    }
    uint8_t ed = option_edits[idx];
    if (ed == 0) sc += 120;        // accent-only match (e.g. voce -> você)
    else if (ed == 1) {
        float sw = slip_weight_of(options[idx], option_length[idx]);
        sc -= (int16_t)((-sw) * 8.0f);  // near-key/swap ~ -50, far-key ~ -65
    } else if (ed == 2) sc -= 110;
    else sc -= 165;                // 3-edit
    return sc;
}

static void prune_and_fastpath(void) {
    // Extract previous word (if any) for 0.01ms Flash bigram lookup
    uint16_t pstart;
    uint8_t plen = 0;
    char pbuf[KB_MAX_WORD + 1], plow[KB_MAX_WORD + 1];
    uint16_t cur_from = (uint16_t)(line_length - 1 - typed_length);
    if (!find_prev_word(cur_from, &pstart, &plen, pbuf, plow)) plen = 0;

    // Sort candidates [1..option_count-1] by fast_cand_score descending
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

    // Never fast-fix by merely chopping a trailing 's' or 'r' (protects rare plurals & PT infinitive verbs like "censurar"!)
    bool chops_sr = (option_count >= 2 && typed_length == option_length[1] + 1 &&
                     memcmp(options[0], options[1], option_length[1]) == 0 &&
                     (options[0][typed_length - 1] == 's' || options[0][typed_length - 1] == 'r'));

    // <2ms INSTANT FAST-PATH (zero transformer steps when candidate #1 is an unambiguous landslide!):
    bool fast_win = false;
    if (!chops_sr && option_count == 2) {
        if (option_edits[1] == 0) fast_win = true;                                                     // accent-only
        else if (option_edits[1] == 1 && option_rank[1] >= 55 && typed_length >= 3) fast_win = true;   // clear 1-edit
        else if (option_edits[1] == 2 && option_rank[1] >= 50 && typed_length >= 6) fast_win = true;   // clear 2-edit long word
        else if (option_edits[1] == 3 && option_rank[1] >= 50 && typed_length >= 7) fast_win = true;   // clear 3-edit long word (approchacs->approaches!)
    } else if (!chops_sr && option_count > 2) {
        if (option_edits[1] == 0 && option_edits[2] > 0) fast_win = true;
        else if (option_edits[1] <= 1 && option_rank[1] >= 115 && (fsc[1] - fsc[2]) >= 85 && typed_length >= 3) fast_win = true;
        else if (option_edits[1] == 2 && option_edits[2] == 3 && option_rank[1] >= 55 && typed_length >= 7) fast_win = true;
        else if (option_edits[1] == 3 && option_rank[1] >= 75 && (fsc[1] - fsc[2]) >= 40 && typed_length >= 7) fast_win = true;
    }

    if (fast_win) {
        job = IDLE;
        options[1][option_length[1]] = 0;
        kb_trace("fast-fix", options[1], fsc[1], option_rank[1]);
        fix_to(1);
        return;
    }

    if (option_count > 1 + MAX_SCORE_CANDIDATES) option_count = 1 + MAX_SCORE_CANDIDATES;
    phase = FIX_READ;
}

static void scan(void) {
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

    // Scan extra first-letter spans (only if primary 1-edit found <= 1 candidate or word is short!)
    if (!scanning_extra_first && (option_count == 1 || typed_length <= 5) && extra_span_count > 0) {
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

    if (option_count == 1 && option2_count > 0) {
        // Promote ranked edit-distance-2 / 3 fallback candidates!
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
        // Remember unfixed unknown word for self-learning if user backspaces and retypes it!
        if (typed_length >= 3 && typed_length <= 15) {
            memcpy(last_unfixed, options[0], typed_length);
            last_unfixed_len = typed_length;
            last_unfixed_start = word_start;
            last_unfixed_erased = false;
        }
        job = IDLE;
        return;
    }
    prune_and_fastpath();
}

static uint8_t word_symbol(char c) {
    return ms_symbol_of((uint8_t)c);
}

// Bring the engine to the text before the typed word, and credit each option with its first letter.
static void read_before(void) {
    uint8_t longest = 0;
    for (uint8_t i = 0; i < option_count; i++) longest = option_length[i] > longest ? option_length[i] : longest;
    bool bos;
    uint16_t start;
    window_of(word_start, FIX_ROOM(longest), &bos, &start);
    if (!reach(bos, start, word_start)) return;
    if (!have_next) {
        job = IDLE;
        return;
    }
    base = ms_length();
    for (uint8_t i = 0; i < option_count; i++) {
        uint8_t at = i;
        for (; at > 0; at--) {
            uint8_t before = order[at - 1];
            if (compare(options[before], option_length[before], options[i], option_length[i]) < 0) break;
            order[at] = before;
        }
        order[at] = i;
        option_logp[i] = next[word_symbol(options[i][0])];
    }
    walk = depth = 0;
    phase = FIX_SCORE;
}

static uint8_t shared(uint8_t a, uint8_t b) {
    uint8_t n = 0;
    while (n < option_length[a] && n < option_length[b] && options[a][n] == options[b][n]) n++;
    return n;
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
    if (typed_upper0 || sentence_start) {
        seg[0] = (char)ms_toupper((uint8_t)seg[0]);
    }
}

static void recase(char *word, uint8_t length) {
    bool all_capitals = typed_length > 1;
    for (uint8_t i = 0; i < typed_length; i++) {
        if (typed[i] == ' ') continue;
        all_capitals &= ms_is_upper((uint8_t)typed[i]);
    }
    bool sent0 = is_after_sentence_punct(word_start);

    // Handle multi-word replacements (e.g. "por que", "really great", "my friend") segment by segment
    uint8_t sp_out = length;
    for (uint8_t i = 0; i < length; i++) {
        if (word[i] == ' ') { sp_out = i; break; }
    }
    if (sp_out < length) {
        bool u0 = ms_is_upper((uint8_t)typed[0]);
        bool u1 = false;
        for (uint8_t i = 0; i + 1 < typed_length; i++) {
            if (typed[i] == ' ') { u1 = ms_is_upper((uint8_t)typed[i + 1]); break; }
        }
        recase_segment(word, sp_out, u0, all_capitals, sent0);
        recase_segment(word + sp_out + 1, (uint8_t)(length - sp_out - 1), u1, all_capitals, false);
        return;
    }
    recase_segment(word, length, ms_is_upper((uint8_t)typed[0]), all_capitals, sent0);
}

// Replace the typed word and its trigger char (space or punctuation) in the typed capitals.
static void fix_to(uint8_t chosen) {
    char fixed[KB_MAX_TEXT + 1], orig[KB_MAX_TEXT + 1];
    uint8_t length = option_length[chosen];
    memcpy(fixed, options[chosen], length);
    recase(fixed, length);
    fixed[length] = trigger_char, fixed[length + 1] = 0;
    memcpy(orig, typed, typed_length);
    orig[typed_length] = trigger_char, orig[typed_length + 1] = 0;
    emit(KB_OUT_BACKSPACE, typed_length + 1, 0);
    emit_ex(KB_OUT_TEXT, 0, fixed, orig);
    line_length -= typed_length + 1;
    message_length -= typed_length + 1;  // the word and its space end the run too: typed after any move, and kept
    text_length = word_start;
    drop_after(word_start);
    for (uint8_t i = 0; fixed[i]; i++) put(fixed[i]);
    tried = false;
}

// choose_fix: keeping weighs in KB_KEEP_WEIGHT, a candidate the weight of its kind of slip; the best one is the fix
// when it holds at least KB_FIX_AT of the posterior.
static void decide(uint32_t now) {
    uint8_t chosen = 0;
    bool fixing = false;
    int32_t trace_score = 0;

    if (shortcut_fix) {
        // Mandatory expansion (e.g. "pq" -> best of the 4 porquês)
        float best_lp = -1e30f;
        for (uint8_t i = 1; i < option_count; i++) {
            if (option_logp[i] > best_lp) {
                best_lp = option_logp[i];
                chosen = i;
            }
        }
        fixing = (chosen > 0);
        trace_score = (int32_t)(best_lp * 100.0f);
    } else if (confusable_fix) {
        float best_lp = -1e30f, second_lp = -1e30f;
        for (uint8_t i = 1; i < option_count; i++) {
            if (option_logp[i] > best_lp) {
                second_lp = best_lp;
                best_lp = option_logp[i];
                chosen = i;
            } else if (option_logp[i] > second_lp) {
                second_lp = option_logp[i];
            }
        }
        float gain = best_lp - option_logp[0];
        float gap = (option_count > 2) ? (best_lp - second_lp) : 10.0f;
        float margin = lookback_fix ? 4.0f : KB_CONFUSABLE_MARGIN;
        fixing = chosen && gain >= margin && gap >= KB_CONFUSABLE_RUNNER_UP_GAP;
        trace_score = (int32_t)(gain * 100.0f);
        if (!fixing) chosen = 0;
    } else {
        float scores[OPTIONS], top = option_logp[0] + KB_KEEP_WEIGHT, total = 0;
        scores[0] = top;
        for (uint8_t i = 1; i < option_count; i++) {
            scores[i] = option_logp[i] + slip_weight_of(options[i], option_length[i]);
            if (scores[i] > top) top = scores[i], chosen = i;
        }
        for (uint8_t i = 0; i < option_count; i++) total += expf(scores[i] - top);
        float thresh = lookback_fix ? 0.72f : KB_FIX_AT;
        fixing = chosen && 1 / total >= thresh;
        trace_score = (int32_t)(100 / total);

        // If a single-word typo had plausible candidates but fell short of threshold (e.g. "mny"->61% "my"),
        // save top-3 candidates for 2-word bidirectional lookback when the next word finishes!
        if (!fixing && !lookback_fix && !space_shift_fix && trigger_char == ' ' && option_count > 1) {
            float best_cand = -1e30f;
            for (uint8_t i = 1; i < option_count; i++) {
                if (scores[i] > best_cand) best_cand = scores[i];
            }
            // Save if best candidate was within ~4 nats of keeping (i.e. >= ~2% plausibility)
            if (best_cand >= scores[0] - 4.0f) {
                lb.valid = true;
                lb.confusable = false;
                lb.start = word_start;
                lb.typed_len = typed_length;
                memcpy(lb.typed, typed, typed_length);
                lb.cand_count = 1;
                memcpy(lb.cand[0], options[0], option_length[0]);
                lb.cand_len[0] = option_length[0];
                // Pick up to 3 highest-scoring candidates
                bool used[OPTIONS] = {false};
                for (uint8_t k = 0; k < 3 && lb.cand_count < 4; k++) {
                    uint8_t best_i = 0;
                    float bv = -1e30f;
                    for (uint8_t i = 1; i < option_count; i++) {
                        if (!used[i] && scores[i] > bv) { bv = scores[i]; best_i = i; }
                    }
                    if (!best_i) break;
                    used[best_i] = true;
                    memcpy(lb.cand[lb.cand_count], options[best_i], option_length[best_i]);
                    lb.cand_len[lb.cand_count] = option_length[best_i];
                    lb.cand_count++;
                }
            }
        }
    }

    // Also save kept single-word confusables (e.g. "phase", "tough", "mas", "esta") for 2-word lookback!
    if (!fixing && confusable_fix && !lookback_fix && trigger_char == ' ' && option_count > 1) {
        lb.valid = true;
        lb.confusable = true;
        lb.start = word_start;
        lb.typed_len = typed_length;
        memcpy(lb.typed, typed, typed_length);
        lb.cand_count = option_count < 4 ? option_count : 4;
        for (uint8_t i = 0; i < lb.cand_count; i++) {
            memcpy(lb.cand[i], options[i], option_length[i]);
            lb.cand_len[i] = option_length[i];
        }
    }

    ms_truncate(base);
    job = IDLE;
    char trace[2 * (KB_MAX_WORD + 1) + 2];  // typed>chosen; keeping, chosen is the typed word
    memcpy(trace, typed, typed_length);
    trace[typed_length] = '>';
    memcpy(trace + typed_length + 1, options[chosen], option_length[chosen]);
    trace[typed_length + 1 + option_length[chosen]] = 0;
    kb_trace(fixing ? (shortcut_fix ? "pq-fix" : space_shift_fix ? "sp-fix" : lookback_fix ? "lb-fix" : confusable_fix ? "ctx-fix" : "fix") : "keep",
             trace, trace_score, (int32_t)(now - job_started));
    if (fixing) {
        lb.valid = false;
        last_unfixed_len = 0;
        fix_to(chosen);
    } else {
        if (!confusable_fix && !lookback_fix && !space_shift_fix && typed_length >= 3 && typed_length <= 15) {
            memcpy(last_unfixed, options[0], typed_length);
            last_unfixed_len = typed_length;
            last_unfixed_start = word_start;
            last_unfixed_erased = false;
        }
        if (!lookback_fix && !space_shift_fix) {
            maybe_auto_cap_inplace();
        }
    }
}

// One step of reading the options in order, each prefix once: read the next letter of the option in hand, then
// credit every option that starts with what is read with the probability of its next letter (or of the space
// after it).
static void score_step(uint32_t now) {
    uint8_t w = order[walk];
    if (depth == option_length[w]) {
        if (++walk == option_count) {
            decide(now);
            return;
        }
        uint8_t v = order[walk];
        depth = shared(w, v);
        ms_truncate(base + depth);
        w = v;
    }
    ms_step(word_symbol(options[w][depth++]), ahead);
    for (uint8_t i = 0; i < option_count; i++) {
        if (option_length[i] < depth || memcmp(options[i], options[w], depth)) continue;
        option_logp[i] += ahead[option_length[i] > depth ? word_symbol(options[i][depth]) : symbol_of(trigger_char)];
    }
}

static void fix_work(uint32_t now) {
    switch (phase) {
        case FIX_LOOK:
            look();
            return;
        case FIX_SCAN:
            scan();
            return;
        case FIX_READ:
            read_before();
            return;
        case FIX_SCORE:
            score_step(now);
            return;
    }
}

void kb_work(uint32_t now) {
    if (mode == KB_OFF || !known) return;
    if (job == FIXING) {
        fix_work(now);
        return;
    }
    if (job == LISTING) {
        list_step(now);
        return;
    }
    if (job == ROLLING) {
        roll_step(now);
        return;
    }
    bool bos;
    uint16_t start;
    window_of(text_length, ROLL_ROOM, &bos, &start);
    if (!reach(bos, start, text_length)) return;
    if (job == IDLE && !tried && !holding && have_next && now - last_key >= KB_PAUSE_MS && may_suggest()) {
        start_listing(now);
    }
}
