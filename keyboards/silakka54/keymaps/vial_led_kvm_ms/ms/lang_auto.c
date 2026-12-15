#include "lang_auto.h"

#include <string.h>

#include "rules.h"
#include "symbols.h"
#include "words.h"

#define AUTO_PAUSE_MS 5000u

static kb_dict_t en_dict, pt_dict;
static kb_bloom_t en_bloom, pt_bloom;
static bool ready = false;

static char cur_word[KB_MAX_WORD + 1];
static uint8_t wlen = 0;
static bool wbad = false;

static int8_t lang_bias = 0;        // negative = EN, positive = PT-BR, clamped [-5, +5]
static uint16_t phrase_words = 0;
static uint32_t last_at = 0;

// High-precision everyday EN stopwords (unmistakably English).
static const char *const STOP_EN[] = {
    "i", "the", "and", "you", "that", "this", "with", "have", "from", "they",
    "would", "there", "their", "what", "about", "which", "when", "where", "who",
    "why", "how", "will", "just", "like", "know", "think", "really", "very",
    "much", "some", "them", "than", "then", "into", "only", "also", "been",
    "were", "was", "are", "not", "but", "for", "your", "our", "his", "her",
    "she", "him", "can", "could", "should", "did", "does", "don't", "can't",
    "won't", "i'm", "it's", "you're", "we're", "they're", "that's", "didn't",
    "doesn't", "isn't", "aren't", "haven't", "i'll", "i've", "hello", "hey",
    "thanks", "please", "sorry", "yes", "yeah", "nope", "maybe", "always",
    "never", "still", "because", "through", "though", "thought", "tough",
    "something", "anything", "everything", "nothing", "someone", "everyone",
    "today", "tomorrow", "yesterday", "tonight", "now", "here", "right",
    "good", "great", "nice", "need", "want", "going", "make", "work",
};

// High-precision everyday PT-BR stopwords & chat words (unmistakably Portuguese).
// Accented forms use internal 1-byte escapes: á=\x80 à=\x81 â=\x82 ã=\x83 é=\x84 ê=\x85 í=\x86 ó=\x87 ô=\x88 õ=\x89 ú=\x8a ç=\x8b
static const char *const STOP_PT[] = {
    "eu", "que", "com", "para", "por", "uma", "um", "uns", "umas", "isso",
    "isto", "esse", "essa", "esses", "essas", "aquele", "aquela", "aqui", "ali",
    "muito", "muita", "muitos", "muitas", "foi", "era", "sou", "somos", "sao",
    "s\x83o", "nao", "n\x83o", "voce", "voc\x85", "voces", "voc\x85s", "tambem",
    "tamb\x84m", "esta", "est\x80", "estou", "estava", "estao", "est\x83o",
    "mas", "mais", "como", "onde", "quando", "porque", "porqu\x85", "tudo",
    "nada", "ninguem", "ningu\x84m", "alguem", "algu\x84m", "bem", "bom", "boa",
    "dia", "noite", "tarde", "hoje", "ontem", "amanha", "amanh\x83", "agora",
    "sempre", "nunca", "ja", "j\x80", "ate", "at\x84", "pelo", "pela", "pelos",
    "pelas", "dos", "das", "nos", "n\x87s", "nas", "meu", "minha", "meus",
    "minhas", "seu", "sua", "seus", "suas", "dele", "dela", "deles", "delas",
    "eles", "elas", "obrigado", "obrigada", "valeu", "ola", "ol\x80", "oi",
    "tchau", "sim", "entao", "ent\x83o", "so", "s\x87", "ne", "n\x84", "pra",
    "pro", "tava", "ta", "t\x80", "vc", "pq", "tb", "tbm", "blz", "quero",
    "queria", "preciso", "posso", "pode", "vou", "vai", "vamos", "fazer",
    "feito", "tenho", "tem", "tinha", "sei", "sabe", "acho", "acha", "cara",
    "mano", "gente", "coisa", "coisas", "tempo", "melhor", "pior", "mesmo",
    "ainda", "depois", "antes", "sobre", "entre", "sem", "nem", "ou", "qual",
    "quem", "quanto", "quanta", "otimo", "\x87timo", "dificil", "dif\x86""cil",
    "facil", "f\x80""cil", "coracao", "cora\x8b\x83o", "informacao", "informa\x8b\x83o",
};

static bool in_list(const char *const *list, uint8_t count, const char *w, uint8_t len) {
    for (uint8_t i = 0; i < count; i++) {
        const char *s = list[i];
        if (strlen(s) == len && memcmp(s, w, len) == 0) return true;
    }
    return false;
}

static int8_t classify_word(const char *w, uint8_t len) {
    if (!ready || len == 0 || len > KB_MAX_WORD) return 0;

    // Any accented byte inside the word is 100% Portuguese
    for (uint8_t i = 0; i < len; i++) {
        if (ms_is_accent_lower((uint8_t)w[i])) return 4;
    }

    if (in_list(STOP_PT, (uint8_t)(sizeof(STOP_PT) / sizeof(STOP_PT[0])), w, len)) return 3;
    if (in_list(STOP_EN, (uint8_t)(sizeof(STOP_EN) / sizeof(STOP_EN[0])), w, len)) return -3;

    // Single-letter ASCII words other than "i" (handled above) are ambiguous ("a", "o", "e")
    if (len == 1) return 0;

    bool in_en = kb_dict_has(&en_dict, w, len) || kb_bloom_has(&en_bloom, w, len);
    bool in_pt = kb_dict_has(&pt_dict, w, len) || kb_bloom_has(&pt_bloom, w, len);
    bool pt_acc = (!in_pt && kb_dict_has_unaccented(&pt_dict, w, len));

    // English apostrophe contractions (e.g. "wouldn't", "she's")
    for (uint8_t i = 0; i < len; i++) {
        if (w[i] == '\'') return in_en ? -3 : 0;
    }

    if (!in_en && (in_pt || pt_acc)) return 2;
    if (in_en && !in_pt && !pt_acc) return -2;

    // Unknown word (likely typo): fast 1-edit disambiguation on words >= 4 chars
    if (!in_en && !in_pt && !pt_acc && len >= 4) {
        bool en_e1 = kb_dict_has_edit1(&en_dict, w, len);
        bool pt_e1 = kb_dict_has_edit1(&pt_dict, w, len);
        if (pt_e1 && !en_e1) return 2;
        if (en_e1 && !pt_e1) return -2;
    }

    return 0;
}

static bool is_boundary(char c) {
    return c == ' ' || c == '.' || c == ',' || c == '!' || c == '?' || c == ';' || c == ':';
}

bool lang_auto_init(const uint8_t *packed_en_words, const uint8_t *packed_pt_words) {
    ready = kb_dict_open(&en_dict, packed_en_words) && kb_dict_open(&pt_dict, packed_pt_words);
    lang_auto_reset();
    return ready;
}

// Is this word valid in the *inactive* language's Tier-1? (loanword guard: "panic", "real", "mmap"...)
bool lang_auto_other_dict_has(const char *w, uint8_t len, kb_lang_t active_lang) {
    if (!ready || len == 0 || len > KB_MAX_WORD) return false;
    return kb_dict_has((active_lang == KB_LANG_PT) ? &en_dict : &pt_dict, w, len);
}

// Is this word in the *inactive* language's Tier-1 MKW3 (not just the Tier-2 Bloom)?
// Distinguishes real old-language words from obscure Tier-2 collisions when deciding
// whether a retro-fix on language flip may re-evaluate a committed slot.
bool lang_auto_other_tier1_has(const char *w, uint8_t len, kb_lang_t active_lang) {
    if (!ready || len == 0 || len > KB_MAX_WORD) return false;
    return (active_lang == KB_LANG_PT) ? kb_dict_has(&en_dict, w, len)
                                       : kb_dict_has(&pt_dict, w, len);
}

void lang_auto_set_blooms(const uint8_t *packed_en_bloom, const uint8_t *packed_pt_bloom) {
    kb_bloom_open(&en_bloom, packed_en_bloom);
    kb_bloom_open(&pt_bloom, packed_pt_bloom);
}

void lang_auto_reset(void) {
    wlen = 0;
    wbad = false;
    lang_bias = 0;
    phrase_words = 0;
    last_at = 0;
}

void lang_auto_backspace(void) {
    if (wlen > 0) wlen--;
    if (wlen == 0) wbad = false;
}

kb_lang_t lang_auto_on_char(char c, uint32_t now, kb_lang_t cur_lang) {
    if (!ready) return cur_lang;

    if (last_at != 0 && (now - last_at) > AUTO_PAUSE_MS) {
        wlen = 0;
        wbad = false;
        lang_bias = 0;
        phrase_words = 0;
    }
    last_at = now;

    uint8_t uc = (uint8_t)c;

    // Any directly typed Portuguese accent immediately locks into PT-BR for this phrase
    if (ms_is_accent_lower(uc) || ms_is_accent_upper(uc)) {
        if (!wbad && wlen < KB_MAX_WORD) cur_word[wlen++] = (char)ms_tolower(uc);
        else wbad = true;
        lang_bias = 4;
        return KB_LANG_PT;
    }

    if (ms_is_letter(uc) || c == '\'') {
        if (!wbad && wlen < KB_MAX_WORD) cur_word[wlen++] = (char)ms_tolower(uc);
        else wbad = true;
        return cur_lang;
    }

    kb_lang_t target = cur_lang;

    if (is_boundary(c) && wlen > 0 && !wbad) {
        int8_t vote = classify_word(cur_word, wlen);
        phrase_words++;

        if (vote != 0) {
            int16_t nb = (int16_t)lang_bias + (int16_t)vote;
            if (nb > 5) nb = 5;
            if (nb < -5) nb = -5;
            lang_bias = (int8_t)nb;

            if (phrase_words == 1 && vote >= 2) {
                target = KB_LANG_PT;
            } else if (phrase_words == 1 && vote <= -2) {
                target = KB_LANG_EN;
            } else if (vote >= 3) {
                target = KB_LANG_PT;  // unmistakable PT stopword ("tudo", "voce", "nao"...): flip even mid-sentence
            } else if (vote <= -3) {
                target = KB_LANG_EN;  // unmistakable EN stopword: flip even mid-sentence
            } else if (lang_bias >= 2) {
                target = KB_LANG_PT;
            } else if (lang_bias <= -2) {
                target = KB_LANG_EN;
            }
        }
    }

    wlen = 0;
    wbad = false;

    // Sentence end: soften bias so next sentence in opposite language flips within 1-2 words
    if (c == '.' || c == '!' || c == '?') {
        if (lang_bias > 1) lang_bias = 1;
        else if (lang_bias < -1) lang_bias = -1;
        phrase_words = 0;
    }

    return target;
}
