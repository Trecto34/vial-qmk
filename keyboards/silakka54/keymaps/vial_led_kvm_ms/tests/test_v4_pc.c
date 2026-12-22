// PC test harness for the v4 on-keyboard autocorrect engine (exact firmware code).
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "keyboard.h"
#include "lang_auto.h"
#include "symbols.h"

extern const uint8_t ms_v4_model_data[];
extern const uint8_t ms_words_en_data[], ms_bigrams_en_data[], ms_bloom_en_data[];
extern const uint8_t ms_words_pt_data[], ms_bigrams_pt_data[], ms_bloom_pt_data[];

static uint32_t now_ms = 0;
static kb_lang_t g_lang = KB_LANG_EN;
static bool g_auto = true;

static char screen[2048];
static int cursor = 0;

static void apply_output(kb_out_t *o) {
    if (o->kind == KB_OUT_BACKSPACE) {
        int n = o->count;
        while (n-- > 0 && cursor > 0) { memmove(screen + cursor - 1, screen + cursor, strlen(screen) - cursor + 1); cursor--; }
    } else {
        int l = (int)strlen(o->text);
        memmove(screen + cursor + l, screen + cursor, strlen(screen) - cursor + 1);
        memcpy(screen + cursor, o->text, l);
        cursor += l;
    }
}

static void pump(void) {
    kb_work(now_ms);
    kb_out_t o;
    while (kb_output(&o)) apply_output(&o);
}

static void idle(uint32_t ms) {
    for (uint32_t i = 0; i < ms; i++) { now_ms++; pump(); }
}

static void screen_insert(char c) {
    memmove(screen + cursor + 1, screen + cursor, strlen(screen) - cursor + 1);
    screen[cursor++] = c;
}

static void type_ch(char c) {
    if (g_auto && !kb_frozen()) {  // matches Core 1: frozen mode skips language detection
        kb_lang_t want = lang_auto_on_char(c, now_ms, g_lang);
        if (want != g_lang) {
            const uint8_t *w = (want == KB_LANG_PT) ? ms_words_pt_data : ms_words_en_data;
            const uint8_t *bg = (want == KB_LANG_PT) ? ms_bigrams_pt_data : ms_bigrams_en_data;
            const uint8_t *bl = (want == KB_LANG_PT) ? ms_bloom_pt_data : ms_bloom_en_data;
            if (kb_swap_lang_v4(w, bg, bl, want)) g_lang = want;
        }
    }
    kb_verdict_t v = kb_key_char(c, now_ms);
    if (v == KB_PASS) screen_insert(c);
    pump();
}

static void bspc(void) { kb_key_backspace(now_ms); pump(); }

// UTF-8 -> internal 1-byte PT encoding (for feeding typed text; typed text is normally unaccented ASCII)
static int utf8_to_internal(const char *s, uint8_t *out) {
    int n = 0;
    while (*s) {
        unsigned char b = (unsigned char)*s;
        if (b < 0x80) { out[n++] = b; s++; }
        else {
            unsigned char b2 = (unsigned char)s[1];
            uint32_t cp = 0;
            if ((b & 0xE0) == 0xC0) { cp = ((b & 0x1Fu) << 6) | (b2 & 0x3Fu); s += 2; }
            else { cp = ((b & 0x0Fu) << 12) | ((b2 & 0x3Fu) << 6) | ((unsigned char)s[2] & 0x3Fu); s += 3; }
            switch (cp) {
                case 0xE1: out[n++] = MS_CH_A_ACUTE; break; // á
                case 0xE0: out[n++] = MS_CH_A_GRAVE; break;
                case 0xE2: out[n++] = MS_CH_A_CIRC;  break;
                case 0xE3: out[n++] = MS_CH_A_TILDE; break;
                case 0xE9: out[n++] = MS_CH_E_ACUTE; break;
                case 0xEA: out[n++] = MS_CH_E_CIRC;  break;
                case 0xED: out[n++] = MS_CH_I_ACUTE; break;
                case 0xF3: out[n++] = MS_CH_O_ACUTE; break;
                case 0xF4: out[n++] = MS_CH_O_CIRC;  break;
                case 0xF5: out[n++] = MS_CH_O_TILDE; break;
                case 0xFA: out[n++] = MS_CH_U_ACUTE; break;
                case 0xE7: out[n++] = MS_CH_C_CED;   break;
                default: out[n++] = '?'; break;
            }
        }
    }
    return n;
}

static void utf8_of(uint8_t c, char *out) {
    static const char *ACC[12] = {"\xC3\xA1","\xC3\xA0","\xC3\xA2","\xC3\xA3","\xC3\xA9","\xC3\xAA","\xC3\xAD","\xC3\xB3","\xC3\xB4","\xC3\xB5","\xC3\xBA","\xC3\xA7"};
    if (c < 0x80) { out[0] = (char)c; out[1] = 0; }
    else if (c >= 0x80 && c <= 0x8B) { strcpy(out, ACC[c - 0x80]); }
    else if (c >= 0x90 && c <= 0x9B) {
        char t[8]; utf8_of((uint8_t)(c - 0x10), t);
        // uppercase the UTF-8
        t[1] = (char)(t[1] - 0x20); // C3 A1 -> C3 81 works for these accents
        strcpy(out, t);
    }
    else { out[0] = '?'; out[1] = 0; }
}

static void screen_utf8(char *out) {
    char *p = out;
    for (int i = 0; screen[i]; i++) { char t[8]; utf8_of((uint8_t)screen[i], t); strcpy(p, t); p += strlen(t); }
    *p = 0;
}

void kb_trace(const char *event, const char *detail, int32_t a, int32_t b);
void kb_trace(const char *event, const char *detail, int32_t a, int32_t b) {
    fprintf(stderr, "  [TRACE] %-8s %s  (%d,%d)\n", event, detail, a, b);
}
#include "learner.h"
#include "gaming.h"
#include "words.h"
bool ms_learn_word_is_valid(const char *w, uint8_t len) { return kb_words_has(w, len); }

static int pass = 0, fail = 0;
static kb_lang_t force_lang = KB_LANG_EN;
static void check(const char *typed, const char *expect, uint32_t settle_ms) {
    screen[0] = 0; cursor = 0;
    ms_learn_reset();
    kb_new_line(); lang_auto_reset();
    if (force_lang == KB_LANG_EN) kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN);
    else kb_open_v4(ms_v4_model_data, ms_words_pt_data, ms_bigrams_pt_data, ms_bloom_pt_data, KB_LANG_PT);
    g_lang = force_lang;
    uint8_t ib[512];
    int n = utf8_to_internal(typed, ib);
    for (int i = 0; i < n; i++) {
        type_ch((char)ib[i]);
        for (int t = 0; t < 70; t++) { now_ms++; pump(); }  // 1 kHz core-1 loop between keys
    }
    idle(settle_ms);
    char got[2048]; screen_utf8(got);
    if (strcmp(got, expect) == 0) { pass++; printf("PASS  %s\n      -> %s\n", typed, got); }
    else { fail++; printf("FAIL  %s\n      got:    %s\n      expect: %s\n", typed, got, expect); }
}

int main(void) {
    if (!kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN)) { printf("open EN failed\n"); return 1; }
    lang_auto_init(ms_words_en_data, ms_words_pt_data);
    lang_auto_set_blooms(ms_bloom_en_data, ms_bloom_pt_data);

    // 1. Auto-cap + sentence capitalization (EN)
    force_lang = KB_LANG_EN;
    check("i speak english and portuguese in brazil. the led is dimeed now.", "I speak English and Portuguese in Brazil. The led is dimmed now.", 600);
    // 2. Classic typos, first-letter, 3-edit
    check("there a rea better approchacs for this.", "there are better approaches for this.", 600);
    // 3. Deferred confusable resolved by right context
    check("the phase ends when you press enter.", "the phrase ends when you press enter.", 600);
    check("mny friend will come with me.", "my friend will come with me.", 600);
    // 4. PT porquês (auto-flip to PT on word 1)
    force_lang = KB_LANG_EN;
    check("pq voce nao veio? nao fui pq estava cansado.", "por que você não veio? Não fui porque estava cansado.", 600);
    check("voce nao veio ontem, pq?", "você não veio ontem, por quê?", 600);
    check("nao sei o pq disso tudo.", "não sei o porquê disso tudo.", 600);
    // 5. Do-no-harm: valid PT words untouched
    force_lang = KB_LANG_PT;
    check("ele e muito esperto e espertinho.", "ele é muito esperto e espertinho.", 600);
    check("eu tentei mas nao deu certo.", "eu tentei mas não deu certo.", 600);
    check("nao fui pq eu precisava mt ir no caralho dessa porra.", "não fui porque eu precisava mt ir no caralho dessa porra.", 600);
    // 6. Space-shift fixes
    force_lang = KB_LANG_EN;
    check("this is reall ygreate my friend.", "this is really great my friend.", 600);
    check("me uamig otudo be mcom voce?", "meu amigo tudo bem com você?", 600);
    // 7. Code-switching mid-sentence
    force_lang = KB_LANG_EN;
    check("o kernel deu panic no mmap do firmware.", "o kernel deu panic no mmap do firmware.", 600);

    // 8. Do-no-harm: clean sentences must pass through untouched
    force_lang = KB_LANG_EN;
    check("the area is real and everything works fine.", "the area is real and everything works fine.", 600);
    check("i really think this is great news for us.", "I really think this is great news for us.", 600);
    force_lang = KB_LANG_PT;
    check("essa mesa e real e muito bonita.", "essa mesa \u00e9 real e muito bonita.", 600);
    force_lang = KB_LANG_PT;
    check("o github tem o codigo do firmware.", "o GitHub tem o c\u00f3digo do firmware.", 600);
    // 9. EN -> PT switch mid-conversation
    force_lang = KB_LANG_EN;
    check("hello my friend, tudo bem com voce amanha?", "hello my friend, tudo bem com você amanhã?", 600);
    // 10. First-letter + classic typos
    force_lang = KB_LANG_EN;
    check("nad htere is brigness at all.", "and there is brightness at all.", 600);

    // 11. v4.1: PT short-homograph + e/é routing + word-1 flips + UTF-8 backspace counts
    force_lang = KB_LANG_EN;
    check("nao sei por que voce nao veio.", "n\u00e3o sei por que voc\u00ea n\u00e3o veio.", 600);
    check("meu amigo nao e voce?", "meu amigo n\u00e3o \u00e9 voc\u00ea?", 600);
    check("eu e voce vamos juntos.", "eu e voc\u00ea vamos juntos.", 600);
    // "so" in English context stays "so"
    check("so i think we should go now.", "so I think we should go now.", 600);
    // "so" -> "só" only with PT context (>= 2 consecutive PT tokens)
    force_lang = KB_LANG_PT;
    check("eu so quero cafe agora.", "eu s\u00f3 quero caf\u00e9 agora.", 600);
    force_lang = KB_LANG_EN;

    // 12. v4.1: static tech/dev loanwords stay verbatim in PT sentences
    force_lang = KB_LANG_PT;
    check("o kernel deu panic no mmap do firmware.", "o kernel deu panic no mmap do firmware.", 600);
    force_lang = KB_LANG_EN;

    // 13. v4.1 Syntax-Lock: CLI/code lines pass through untouched, reset on Enter
    // v4.1.1: "orgin" is committed (space) BEFORE "--" arrives, so the 1-edit fix to "origin"
    // legitimately fires; the syntax-lock then freezes everything AFTER it ("main --force").
    check("git push orgin main --force", "git push origin main --force", 600);
    check("curl -sL http://x | grep keernel", "curl -sL http://x | grep keernel", 600);
    check("the htere is brigness at all.", "the there is brightness at all.", 600);  // prose: still fixes

    // 14. v4.1 camelCase identifiers lock the line
    check("set myVarName to the maxVal here", "set myVarName to the maxVal here", 600);

    // 11. 1-tap Backspace undo: fix then revert + ignore
    {
        screen[0] = 0; cursor = 0;
        kb_new_line(); lang_auto_reset(); g_lang = kb_lang();
        const char *t = "nad ";
        uint8_t ib[512]; int n = utf8_to_internal(t, ib);
        for (int i = 0; i < n; i++) { type_ch((char)ib[i]); for (int q = 0; q < 70; q++) { now_ms++; pump(); } }
        char before[2048]; screen_utf8(before);
        if (strcmp(before, "and ") != 0) { fail++; printf("FAIL  undo: expected fix 'and ' got '%s'\n", before); }
        else {
            kb_undo_last_fix("nad ", 4);  // core0 replayed the orig text; engine repairs line + ignores
            for (int q = 0; q < 100; q++) { now_ms++; pump(); }
            // retype the same typo: must NOT be fixed again this session
            const char *t2 = "nad ";
            uint8_t ib2[512]; int n2 = utf8_to_internal(t2, ib2);
            screen[0] = 0; cursor = 0;
            kb_new_line(); lang_auto_reset();
            for (int i = 0; i < n2; i++) { type_ch((char)ib2[i]); for (int q = 0; q < 70; q++) { now_ms++; pump(); } }
            char after2[2048]; screen_utf8(after2);
            if (strcmp(after2, "nad ") == 0) { pass++; printf("PASS  undo: nad fixed, reverted via kb_undo_last_fix, then ignored on retype\n"); }
            else { fail++; printf("FAIL  undo: retype gave '%s' (want nad )\n", after2); }
        }
    }

    // 15. v4.1 learner: manual typo fix -> opposite-hand transposition boost (< 40 ms flight)
    {
        ms_learn_reset();
        kb_new_line();
        // simulate: typed "keybaord" (fast, 30 ms flights), deleted it, retyped "keyboard "
        const char *t = "keybaord";
        uint32_t now = 10000;
        for (int i = 0; t[i]; i++) { kb_key_char(t[i], now); now += 30; }
        for (int i = 0; i < 8; i++) { kb_key_backspace(now); now += 25; }
        const char *r = "keyboard";
        for (int i = 0; r[i]; i++) { kb_key_char(r[i], now); now += 30; }
        kb_key_char(' ', now);  // word boundary -> classify manual typo fix
        kb_work(now);
        float bonus = ms_learn_motor_bonus("keybaord", 8, "keyboard", 8, 30);
        float slowb = ms_learn_motor_bonus("keybaord", 8, "keyboard", 8, 120);
        if (bonus > 0.5f && slowb == 0.0f) { pass++; printf("PASS  learner: transposition boosted (fast only)\n"); }
        else { fail++; printf("FAIL  learner: bonus=%.2f slow=%.2f\n", bonus, slowb); }
    }

    // 16. v4.1 learner: mind change is ignored (no learning)
    {
        ms_learn_reset();
        kb_new_line();
        uint32_t now = 20000;
        const char *t = "hello";
        for (int i = 0; t[i]; i++) { kb_key_char(t[i], now); now += 40; }
        for (int i = 0; i < 5; i++) { kb_key_backspace(now); now += 25; }
        now += 4000;  // > 3 s pause
        const char *r = "goodbye";
        for (int i = 0; r[i]; i++) { kb_key_char(r[i], now); now += 40; }
        kb_key_char(' ', now);
        kb_work(now);
        if (ms_learn_word_bonus("goodbye", 7) == 0.0f && ms_learn_undo_rate() == 0.0f) {
            pass++; printf("PASS  learner: mind change ignored\n");
        } else { fail++; printf("FAIL  learner: mind change learned something\n"); }
    }

    // 17. v4.1 learner: autocorrect undo boosts the raw word in the user dictionary
    {
        ms_learn_reset();
        screen[0] = 0; cursor = 0;
        ms_learn_reset(); kb_new_line(); lang_auto_reset();
        kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN);
        g_lang = KB_LANG_EN;
        now_ms = 30000;
        const char *t = "nad ";
        uint8_t ib[512]; int n = utf8_to_internal(t, ib);
        for (int i = 0; i < n; i++) { type_ch((char)ib[i]); for (int q = 0; q < 70; q++) { now_ms++; pump(); } }
        float before = ms_learn_word_bonus("nad", 3);
        kb_undo_last_fix("nad ", 4);
        float after = ms_learn_word_bonus("nad", 3);
        if (after > before && after >= 0.35f) { pass++; printf("PASS  learner: undo boosted raw word (%.2f -> %.2f)\n", before, after); }
        else { fail++; printf("FAIL  learner: undo boost missing (%.2f -> %.2f)\n", before, after); }
    }

    // 18. v4.1 learner: persistence snapshot round-trip
    {
        uint8_t buf[256]; uint16_t len = 0;
        ms_learn_snapshot(buf, &len);
        ms_learn_reset();
        ms_learn_restore(buf, len);
        float after = ms_learn_word_bonus("nad", 3);
        if (after >= 0.35f) { pass++; printf("PASS  learner: snapshot/restore round-trip\n"); }
        else { fail++; printf("FAIL  learner: restore lost user dict (bonus=%.2f)\n", after); }
    }

    // 19. v4.1 SOCD unit tests
    {
        socd_state_t st; memset(&st, 0, sizeof st);
        uint8_t m;
        // NEUTRAL: A+D = neither; release D -> A returns
        m = ms_socd_event(&st, SOCD_NEUTRAL, 0, true);   // A down
        m = ms_socd_event(&st, SOCD_NEUTRAL, 1, true);   // D down while A held
        bool n_ok = (m == 0);
        m = ms_socd_event(&st, SOCD_NEUTRAL, 1, false);  // D up
        n_ok = n_ok && (m == 1);
        // LAST_WIN: newest input wins
        memset(&st, 0, sizeof st);
        m = ms_socd_event(&st, SOCD_LAST_WIN, 0, true);  // A
        m = ms_socd_event(&st, SOCD_LAST_WIN, 1, true);  // D (newest)
        bool l_ok = (m == 2);
        m = ms_socd_event(&st, SOCD_LAST_WIN, 1, false); // D up -> A restored
        l_ok = l_ok && (m == 1);
        // OFF: both register
        memset(&st, 0, sizeof st);
        m = ms_socd_event(&st, SOCD_OFF, 2, true);
        m = ms_socd_event(&st, SOCD_OFF, 3, true);
        bool o_ok = (m == 0x0C);
        if (n_ok && l_ok && o_ok) { pass++; printf("PASS  SOCD: neutral/last-win/off\n"); }
        else { fail++; printf("FAIL  SOCD: n=%d l=%d o=%d\n", n_ok, l_ok, o_ok); }
    }

    // 21. v4.1 dwell-adaptive tapping term
    {
        for (int i = 0; i < 32; i++) ms_dwell_observe(220);  // slow: keep base
        uint16_t slow = ms_adaptive_tapping_term(185);
        for (int i = 0; i < 64; i++) ms_dwell_observe(80);   // fast burst
        uint16_t fast = ms_adaptive_tapping_term(185);
        if (slow == 185 && fast <= 130) { pass++; printf("PASS  tapping term: %u (slow) -> %u (fast)\n", slow, fast); }
        else { fail++; printf("FAIL  tapping term: slow=%u fast=%u\n", slow, fast); }
    }

    // 22. Gaming bypass: typing stays verbatim and neither inference nor the
    // autocorrect learner runs while frozen.
    {
        screen[0] = 0; cursor = 0;
        ms_learn_reset();
        kb_new_line(); lang_auto_reset();
        kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN);
        g_lang = KB_LANG_EN;
        g_auto = true;
        now_ms = 40000;
        kb_freeze(true);
        const char *t = "nad voce ";
        for (int i = 0; t[i]; i++) {
            type_ch(t[i]);
            for (int q = 0; q < 70; q++) { now_ms++; pump(); }
        }
        char got[2048]; screen_utf8(got);

        // This sequence produces a transposition boost when unfrozen (test 15).
        uint32_t now = 45000;
        const char *bad = "keybaord";
        for (int i = 0; bad[i]; i++) { kb_key_char(bad[i], now); now += 30; }
        for (int i = 0; i < 8; i++) { kb_key_backspace(now); now += 25; }
        const char *good = "keyboard";
        for (int i = 0; good[i]; i++) { kb_key_char(good[i], now); now += 30; }
        kb_key_char(' ', now);
        kb_work(now);
        float bonus = ms_learn_motor_bonus("keybaord", 8, "keyboard", 8, 30);
        kb_out_t pending;
        bool no_pending = !kb_output(&pending);
        kb_freeze(false);
        if (strcmp(got, "nad voce ") == 0 && g_lang == KB_LANG_EN && bonus == 0.0f && no_pending) {
            pass++; printf("PASS  gaming: verbatim input, no language switch, inference or learner updates\n");
        } else {
            fail++; printf("FAIL  gaming: got='%s' lang=%d bonus=%.2f pending=%d\n", got, g_lang, bonus, !no_pending);
        }
    }

    // 23. Entering the bypass purges a correction that was already queued.
    {
        bool control_pending = false, frozen_pending = true;
        for (int trial = 0; trial < 2; trial++) {
            ms_learn_reset();
            kb_new_line();
            kb_open_v4(ms_v4_model_data, ms_words_en_data, ms_bigrams_en_data, ms_bloom_en_data, KB_LANG_EN);
            now_ms = 50000 + (uint32_t)trial * 2000;
            const char *t = "htere ";  // not in the session ignore-list from the undo test
            for (int i = 0; t[i]; i++) {
                kb_key_char(t[i], now_ms);
                for (int q = 0; q < 70; q++) { now_ms++; kb_work(now_ms); }
            }
            for (int q = 0; q < 600; q++) { now_ms++; kb_work(now_ms); }
            kb_out_t o;
            if (trial == 0) {
                control_pending = kb_output(&o);
                while (kb_output(&o)) {}  // clean slate for the frozen trial
            } else {
                kb_freeze(true);
                frozen_pending = kb_output(&o);
                kb_freeze(false);
            }
        }
        if (control_pending && !frozen_pending) { pass++; printf("PASS  gaming: queued correction purged on entry\n"); }
        else { fail++; printf("FAIL  gaming: control_pending=%d frozen_pending=%d\n", control_pending, frozen_pending); }
    }

    // 24. Leaving gaming restores normal autocorrection with clean line state.
    force_lang = KB_LANG_EN;
    check("htere ", "there ", 600);

    // 25. MO(1)+G chord: ordinary G passes, the chord toggles once, and both
    // G and its release are swallowed regardless of which key is released first.
    {
        ms_ai_combo_state_t cs = {0};
        ms_ai_combo_result_t r[12];
        int n = 0;
        r[n++] = ms_ai_combo_event(&cs, false, true, true);   // ordinary G press
        r[n++] = ms_ai_combo_event(&cs, false, true, false);  // ordinary G release
        r[n++] = ms_ai_combo_event(&cs, true, false, true);   // Fn down
        r[n++] = ms_ai_combo_event(&cs, false, true, true);   // Fn+G press
        r[n++] = ms_ai_combo_event(&cs, false, true, false);  // G up before Fn
        r[n++] = ms_ai_combo_event(&cs, true, false, false);  // Fn up
        r[n++] = ms_ai_combo_event(&cs, false, true, true);   // G alone again
        r[n++] = ms_ai_combo_event(&cs, false, true, false);
        r[n++] = ms_ai_combo_event(&cs, true, false, true);   // Fn down
        r[n++] = ms_ai_combo_event(&cs, false, true, true);   // Fn+G press
        r[n++] = ms_ai_combo_event(&cs, true, false, false);  // Fn up before G
        r[n++] = ms_ai_combo_event(&cs, false, true, false);  // G up
        bool ok = r[0] == MS_AI_COMBO_PASS && r[1] == MS_AI_COMBO_PASS &&
                  r[2] == MS_AI_COMBO_PASS && r[3] == MS_AI_COMBO_TOGGLE &&
                  r[4] == MS_AI_COMBO_SWALLOW && r[5] == MS_AI_COMBO_PASS &&
                  r[6] == MS_AI_COMBO_PASS && r[7] == MS_AI_COMBO_PASS &&
                  r[8] == MS_AI_COMBO_PASS && r[9] == MS_AI_COMBO_TOGGLE &&
                  r[10] == MS_AI_COMBO_PASS && r[11] == MS_AI_COMBO_SWALLOW;
        if (ok) { pass++; printf("PASS  MO(1)+G: toggle once, swallow chord, either release order\n"); }
        else { fail++; printf("FAIL  MO(1)+G chord state machine\n"); }
    }

    printf("\n%d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
