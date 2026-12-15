#!/usr/bin/env python3
"""Generate the v4.1 capacity suite (500+ tests) for the Silakka54 autocorrect engine.

Tiers:
  T1 EASY        - single-op typos, PT accent stripping, common abbreviations
  T2 CORE        - 1-2 ops per sentence, loanwords, homographs, porquês, do-no-harm
  T3 HARD        - space-shift+typo combos, first-letter slips, retro EN<->PT flips, syntax lock
  T4 HUMAN-LEVEL - multi-error bursts, real-word swaps in context, deferred lattice resolution

Expected outputs are the engine's CANONICAL form of the clean sentence:
  - first word of a line stays lowercase (unless a proper noun: i/I, github/GitHub...)
  - the word after ". ! ?" IS capitalized by the engine
  - PT accents restored, pq expanded, i -> I

Writes test_v41_suite_data.h (C table). Run: python3 gen_v41_suite.py
"""
import random

random.seed(20261215)

ACCENT_MAP = {
    "á": "a", "à": "a", "â": "a", "ã": "a", "é": "e", "ê": "e", "í": "i",
    "ó": "o", "ô": "o", "õ": "o", "ú": "u", "ç": "c",
}

ROWS = ["qwertyuiop", "asdfghjkl", "zxcvbnm"]
NEIGHBORS = {}
for r in ROWS:
    for i, c in enumerate(r):
        n = []
        if i > 0:
            n.append(r[i - 1])
        if i < len(r) - 1:
            n.append(r[i + 1])
        # vertical neighbors (same column, adjacent rows)
        for rr in ROWS:
            if rr != r and c in rr:
                n.append(rr[rr.index(c)])
        NEIGHBORS[c] = n

PROTECTED = set("""panic cache stack heap shader branch commit proxy socket token flash quant
kernel debug nmap ffuf burp sudo buffer string pointer struct class array hash index patch merge
clone script server client packet router driver thread mutex syscall register vector sprite hitbox
frame combo render pipeline swap ioctl mmap null""".split())

# Words the noise generator must not touch (engine intentionally never fixes these)
NEVER_TOUCH = PROTECTED | set("caralho porra merda foda bosta cacete desgraca arrombado palavrão palavrao mt vc tbm blz vlw pqp fdp krl kkk kkkk kkkkk".split())


def strip_accents(w: str) -> str:
    return "".join(ACCENT_MAP.get(c, c) for c in w)

# Real-word filter: noise variants must NOT land on a valid word (that would be an
# intentional real-word swap, not a typo -- those belong only in curated T4 cases).
_REAL_EN = set()
for _p in ("packed/words_en_30k.txt", "packed/words_en_tech.txt"):
    try:
        with open(_p, encoding="utf-8") as _f:
            _REAL_EN.update(strip_accents(w.strip().lower()) for w in _f if w.strip())
    except FileNotFoundError:
        pass
try:
    with open("dicts/br-utf8.txt", encoding="utf-8") as _f:
        _REAL_PT = set(strip_accents(w.strip().lower()) for w in _f if w.strip())
except FileNotFoundError:
    _REAL_PT = set()
try:
    with open("dicts/words_alpha.txt", encoding="utf-8") as _f:
        _REAL_EN.update(w.strip().lower() for w in _f if w.strip())
except FileNotFoundError:
    pass
REAL_WORDS = _REAL_EN | _REAL_PT

# Exact (unstripped) real-word forms: if strip_accents(w) is a real word ON ITS OWN
# ("nos", "e", "esta", "as", "a", "de", "so", "avo", "maquina"), unaccenting it in the
# typed text would create an intentional real-word swap, not a typo. The engine (correctly)
# defers those to the Viterbi lattice, so pools keep them accented in the typed form.
_REAL_EXACT = set()
try:
    with open("dicts/br-utf8.txt", encoding="utf-8") as _f:
        _REAL_EXACT.update(w.strip().lower() for w in _f if w.strip())
except FileNotFoundError:
    pass
try:
    with open("dicts/words_alpha.txt", encoding="utf-8") as _f:
        _REAL_EXACT.update(w.strip().lower() for w in _f if w.strip())
except FileNotFoundError:
    pass
try:
    for _p in ("packed/words_en_30k.txt", "packed/words_en_tech.txt"):
        with open(_p, encoding="utf-8") as _f:
            _REAL_EXACT.update(w.strip().lower() for w in _f if w.strip())
except FileNotFoundError:
    pass



def word_variants(w: str):
    """Realistic single-edit typo variants of a lowercase word."""
    out = {}
    w0 = strip_accents(w.lower())
    if w0 in NEVER_TOUCH or len(w0) < 3 or not w0.isalpha():
        return out
    # adjacent transposition
    for i in range(len(w0) - 1):
        if w0[i] != w0[i + 1]:
            t = w0[:i] + w0[i + 1] + w0[i] + w0[i + 2:]
            if t != w0:
                out.setdefault("transpose", []).append((i, t))
    # drop a letter (not first, keep length >= 3)
    for i in range(1, len(w0)):
        t = w0[:i] + w0[i + 1:]
        out.setdefault("drop", []).append((i, t))
    # double a letter
    for i in range(1, len(w0)):
        t = w0[:i] + w0[i] + w0[i:]
        out.setdefault("double", []).append((i, t))
    # neighbor slip (not first letter: that is its own op for higher tiers)
    for i in range(1, len(w0)):
        for n in NEIGHBORS.get(w0[i], []):
            t = w0[:i] + n + w0[i + 1:]
            out.setdefault("slip", []).append((i, t))
    # first-letter slip
    for n in NEIGHBORS.get(w0[0], []):
        t = n + w0[1:]
        out.setdefault("first", []).append((0, t))
    return out


def make_typo(w: str, ops=("transpose", "drop", "double", "slip"), rng=random):
    v = word_variants(w)
    pool = [t for op in ops if op in v for t in v[op]]
    if not pool:
        return None, None
    i, t = rng.choice(pool)
    return i, t


def pt_unaccent(sentence: str, rng=random) -> str:
    out = []
    for w in sentence.split(" "):
        stripped = strip_accents(w)
        core = stripped.lower().strip(",.!?;:")
        if core in _REAL_EXACT:  # ambiguous real word: keep the accent typed
            out.append(w)
        else:
            out.append(stripped)
    return " ".join(out)


def apply_noise(sentence: str, n_ops: int, rng, allow_first=False, allow_space=True):
    """Apply up to n_ops realistic typo operations to a sentence; returns typed form."""
    words = sentence.split(" ")
    # collect candidate (word_idx, variant) pairs
    cands = []
    for wi, w in enumerate(words):
        base = strip_accents(w.lower())
        ops = ("transpose", "drop", "double", "slip") + (("first",) if allow_first else ())
        v = word_variants(w)
        for op in ops:
            if op in v:
                for i, t in v[op]:
                    cands.append((wi, op, i, t, w))
    if not cands:
        return sentence
    typed_words = list(words)
    used_wi = set()
    ops_done = 0
    rng.shuffle(cands)
    for wi, op, i, t, orig in cands:
        if ops_done >= n_ops:
            break
        if wi in used_wi:
            continue
        if strip_accents(t) in REAL_WORDS:
            continue  # noise must never produce a real word (that is a swap, not a typo)
        w = words[wi]
        low = strip_accents(w.lower())
        # preserve capitalization shape
        if w[0].isupper():
            t2 = t[0].upper() + t[1:]
        else:
            t2 = t
        typed_words[wi] = t2
        used_wi.add(wi)
        ops_done += 1
    if ops_done < n_ops and allow_space:
        # one space-shift between two candidate words
        for wi in range(len(words) - 1):
            if wi in used_wi or wi + 1 in used_wi:
                continue
            a, b = strip_accents(words[wi].lower()), strip_accents(words[wi + 1].lower())
            if not (a.isalpha() and b.isalpha()) or len(a) + len(b) > 20 or len(b) < 3:
                continue
            if words[wi][0].isupper() or words[wi + 1][0].isupper():
                continue
            # move first letter of b onto a: "really great" -> "reall ygreat"
            shifted = a + b[0], b[1:]
            if a + b[0] == shifted[0] and len(shifted[1]) >= 2 and len(shifted[0]) >= 3:
                typed_words[wi] = a + b[0]
                typed_words[wi + 1] = b[1:]
                ops_done += 1
            break
    return " ".join(typed_words)


CASES = []  # (tier, lang_start, typed, expected, tag)


import re as _re
_I_RE = _re.compile(r"\bi\b")
_IM_RE = _re.compile(r"\b(i'm|i'll|i've|i'd)\b")

_PROPER = {
    "english": "English", "portuguese": "Portuguese", "brazil": "Brazil", "brazilian": "Brazilian",
    "spanish": "Spanish", "french": "French", "german": "German", "japanese": "Japanese",
    "monday": "Monday", "tuesday": "Tuesday", "wednesday": "Wednesday", "thursday": "Thursday",
    "friday": "Friday", "saturday": "Saturday", "sunday": "Sunday",
    "january": "January", "february": "February", "april": "April", "june": "June", "july": "July",
    "august": "August", "september": "September", "october": "October", "november": "November",
    "december": "December", "github": "GitHub", "youtube": "YouTube", "macos": "macOS",
    "mondays": "Mondays", "tuesdays": "Tuesdays", "wednesdays": "Wednesdays",
    "thursdays": "Thursdays", "fridays": "Fridays", "saturdays": "Saturdays", "sundays": "Sundays",
}

_SENT_SPLIT = _re.compile(r"(?<=[.!?]) +")

def _cap_sentence(seg: str) -> str:
    seg = seg.strip()
    if not seg:
        return seg
    first, *rest = seg.split(" ", 1)
    if first and first[0].islower():
        first = first[0].upper() + first[1:]
    return first + (" " + rest[0] if rest else "")

def _cap_proper(seg: str) -> str:
    words = seg.split(" ")
    for i, w in enumerate(words):
        low = w.lower().strip(",.!?;:")
        if low in _PROPER:
            words[i] = w.replace(low, _PROPER[low])
    return " ".join(words)

def _cap_segments(s: str) -> str:
    segs = _SENT_SPLIT.split(s)
    # the engine caps only after . ! ? -- the first word of a line stays as typed
    return " ".join([segs[0]] + [_cap_sentence(seg) for seg in segs[1:]])

def canon_en(s: str) -> str:
    s = _I_RE.sub("I", s)
    s = _IM_RE.sub(lambda m: m.group(1).replace("i", "I"), s)
    s = _cap_segments(s)
    return _cap_proper(s)

def canon_pt(s: str) -> str:
    s = _cap_segments(s)
    return _cap_proper(s)

def add(tier, lang, typed, expected, tag):
    if lang == "en" or (isinstance(lang, str) and lang.endswith("en")):
        typed = canon_en(typed)
        expected = canon_en(expected)
    else:
        typed = canon_pt(typed)
        expected = canon_pt(expected)
    CASES.append((tier, lang, typed, expected, tag))


# ============================================================================
# Clean sentence pools (canonical engine-output form)
# ============================================================================

EN_CLEAN = [
    "i think this is a great idea for the project",
    "my friend will come with me tomorrow morning",
    "there are many things we need to fix before friday",
    "we should go to the beach when the weather gets better",
    "thanks for the help, i really appreciate it",
    "the meeting starts at ten so don't be late again",
    "she said the movie was really good and very funny",
    "i don't know what happened to the old server",
    "can you check if the printer is working today",
    "we need more time to finish the second version",
    "the food was great but the service was really slow",
    "i would like to buy a new keyboard next month",
    "he plays the guitar better than anyone i know",
    "they moved to another city last year after the wedding",
    "please don't forget to bring your laptop tomorrow",
    "the weather today is better than yesterday for sure",
    "i always wanted to learn how to cook well",
    "our team won the game because everyone played hard",
    "the book was so good that i read it twice",
    "she wants to travel around the world someday",
    "i usually work from home on mondays and fridays",
    "the car needs a new battery before winter comes",
    "we watched the sunset from the top of the mountain",
    "my brother studies computer science in college now",
    "i hope everything works out fine for you and her",
    "the coffee shop near my house makes great bread",
    "they arrived early because the traffic was light",
    "i need to buy milk, eggs and bread at the market",
    "the concert last night was amazing, really loud",
    "he fixed the bike with just a few simple tools",
    "we should leave now if we want to catch the train",
    "i never thought i would see something like that",
    "the kids are playing outside in the garden today",
    "you did a great job on the presentation today",
    "i can't find my keys anywhere in the house",
    "the dog sleeps all day but barks all night long",
    "we plan to visit our parents during the holidays",
    "the room was quiet so i could sleep very well",
    "i finally finished reading that huge book today",
    "he said he would call me back in ten minutes",
    "she makes the best cake i have ever tasted",
    "the store closes at eight so we still have time",
    "i want to learn portuguese before my trip to brazil",
    "we took the bus because the car had no gas left",
    "the garden looks beautiful after all that rain",
    "i keep my old photos in a box under the bed",
    "they laughed for hours about that silly joke",
    "the machine stopped working in the middle of the night",
    "i wrote a long letter to my grandmother last week",
]

PT_CLEAN = [
    "eu não sei o que aconteceu com o servidor antigo",
    "meu amigo vai viajar comigo amanhã de manhã",
    "existem muitas coisas que precisamos consertar antes de sexta",
    "nós deveríamos ir para a praia quando o tempo melhorar",
    "obrigado pela ajuda, eu realmente agradeço muito",
    "a reunião começa às dez então não se atrase de novo",
    "ela disse que o filme era muito bom e engraçado",
    "eu quero saber onde você comprou esse teclado novo",
    "você pode verificar se a impressora está funcionando hoje",
    "precisamos de mais tempo para terminar a segunda versão",
    "a comida estava ótima mas o serviço foi muito lento",
    "eu gostaria de comprar um teclado novo no próximo mês",
    "ele toca violão melhor do que qualquer pessoa que eu conheço",
    "eles se mudaram para outra cidade no ano passado depois do casamento",
    "por favor não esqueça de trazer o seu notebook amanhã",
    "o tempo hoje está melhor do que ontem com certeza",
    "eu sempre quis aprender a cozinhar muito bem",
    "nosso time venceu o jogo porque todos jogaram muito",
    "o livro era tão bom que eu li duas vezes",
    "ela quer viajar pelo mundo algum dia no futuro",
    "eu normalmente trabalho em casa nas segundas e sextas",
    "o carro precisa de uma bateria nova antes do inverno",
    "assistimos o pôr do sol do topo da montanha",
    "meu irmão estuda ciência da computação na faculdade agora",
    "espero que tudo dê certo para você e para ela",
    "a cafeteria perto da minha casa faz um pão ótimo",
    "eles chegaram cedo porque o trânsito estava leve",
    "eu preciso comprar leite, ovos e pão no mercado",
    "o show de ontem à noite foi incrível, muito alto",
    "ele consertou a bike com apenas algumas ferramentas simples",
    "deveríamos ir embora agora se quisermos pegar o trem",
    "eu nunca pensei que ia ver algo parecido com isso",
    "as crianças estão brincando lá fora no jardim hoje",
    "você fez um ótimo trabalho na apresentação de hoje",
    "eu não encontro minhas chaves em lugar nenhum da casa",
    "o cachorro dorme o dia todo mas late a noite inteira",
    "nós planejamos visitar nossos pais durante as férias",
    "o quarto estava silencioso então eu pude dormir bem",
    "eu finalmente terminei de ler aquele livro gigante hoje",
    "ele disse que me ligaria de volta em dez minutos",
    "ela faz o melhor bolo que eu já provei na vida",
    "a loja fecha às oito então nós ainda temos tempo",
    "quero aprender inglês antes da minha viagem para os estados unidos",
    "pegamos o ônibus porque o carro estava sem gasolina",
    "o jardim ficou lindo depois de toda aquela chuva",
    "eu guardo minhas fotos antigas numa caixa embaixo da cama",
    "eles riram por horas daquela piada sem graça",
    "a máquina parou de funcionar no meio da noite",
    "eu escrevi uma carta longa para a minha avó semana passada",
]

TECH_CLEAN = [
    "vou dar push no github depois do commit do bootloader",
    "o deploy do backend falhou por causa do timeout",
    "preciso atualizar o driver antes de rodar o benchmark",
    "a latência do teclado ficou abaixo de dois milissegundos",
    "o servidor caiu durante o deploy da nova versão",
    "eu vou refatorar essa função antes do próximo release",
    "rode os testes antes de mandar o pull request",
    "o cache do navegador estava cheio e tudo ficou lento",
    "salvei o output do scan na pasta de reports ontem",
    "o firmware do teclado tem dois cores rodando agora",
    "we need to debug the backend before the demo tonight",
    "the commit breaks the build on the older toolchain",
    "run the tests and push the branch when they pass",
    "the timeout on the proxy was too short for the upload",
]

# ============================================================================
# T1 EASY (~150): single typo per sentence + PT accent strip + curated classics
# ============================================================================

# EN: one typo per sentence (55)
for i, s in enumerate(EN_CLEAN[:55]):
    typed = apply_noise(s, 1, random, allow_first=False, allow_space=False)
    if typed != s:
        add(1, "en", typed, s, f"en-1op-{i}")

# PT: accent-stripped + one typo (60)
for i, s in enumerate(PT_CLEAN[:60]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 1, random, allow_first=False, allow_space=False)
    add(1, "pt", typed, s, f"pt-acc-1op-{i}")

# Curated classic EN typos (20)
CLASSIC_EN = [
    ("hte server is down again", "the server is down again"),
    ("nad we need to talk about this", "and we need to talk about this"),
    ("taht was a really good idea", "that was a really good idea"),
    ("adn then everything worked fine", "and then everything worked fine"),
    ("teh movie starts in ten minutes", "the movie starts in ten minutes"),
    ("i dont think we should go today", "i don't think we should go today"),
    ("thsi keyboard feels really nice", "this keyboard feels really nice"),
    ("whats the plan for tonigth?", "what's the plan for tonight?"),
    ("hes coming over tommorow morning", "he's coming over tomorrow morning"),
    ("weve been waiting for hours alredy", "we've been waiting for hours already"),
    ("it was definately the best choice", "it was definitely the best choice"),
    ("i cant beleive you did that", "i can't believe you did that"),
    ("theyre going to love this surprize", "they're going to love this surprise"),
    ("she recieved the package yesterday", "she received the package yesterday"),
    ("we should seperate the two issues", "we should separate the two issues"),
    ("the occurence surprised everyone", "the occurrence surprised everyone"),
    ("my freind lives near the station", "my friend lives near the station"),
    ("i wnat to see that movie again", "i want to see that movie again"),
    ("plese send me the report today", "please send me the report today"),
    ("the anwser was right there all along", "the answer was right there all along"),
]
for i, (t, e) in enumerate(CLASSIC_EN):
    add(1, "en", t, e, f"classic-en-{i}")

# Curated PT accent/abbr classics (17)
CLASSIC_PT = [
    ("nao sei o que fazer agora", "não sei o que fazer agora"),
    ("voce vem aqui comigo hoje?", "você vem aqui comigo hoje?"),
    ("estou muito cansado, tambem", "estou muito cansado, também"),
    ("a reunion e amanha de manha", "a reunião é amanhã de manhã"),
    ("voce nao vai acreditar nisso", "você não vai acreditar nisso"),
    ("tres pessoas chegaram atrasadas", "três pessoas chegaram atrasadas"),
    ("esta tudo pronto para o jantar", "está tudo pronto para o jantar"),
    ("amhca vai ser um dia otimo", "amanhã vai ser um dia ótimo"),
    ("a porta esta aberta desde cedo", "a porta está aberta desde cedo"),
    ("comi um pastel de coracao de galinha", "comi um pastel de coração de galinha"),
    ("nao esqueca o guarda-chuva hoje", "não esqueça o guarda-chuva hoje"),
    ("a aula comeca em cinco minutos", "a aula começa em cinco minutos"),
    ("o irmao dela e muito engracado", "o irmão dela é muito engraçado"),
    ("voce precisa trocar a seneca", "você precisa trocar a senha"),
    ("a festa foi um sucesso, ninguem saiu cedo", "a festa foi um sucesso, ninguém saiu cedo"),
    ("o pao de queijo aqui e muito bom", "o pão de queijo aqui é muito bom"),
    ("voce quer cafe ou cha agora?", "você quer café ou chá agora?"),
]
for i, (t, e) in enumerate(CLASSIC_PT):
    add(1, "pt", t, e, f"classic-pt-{i}")

# ============================================================================
# T2 CORE (~150): 2 ops, loanwords, homographs, porquês, do-no-harm
# ============================================================================

# EN: two typos per sentence (45)
for i, s in enumerate(EN_CLEAN[40:]):
    typed = apply_noise(s, 2, random, allow_first=False, allow_space=False)
    if typed != s:
        add(2, "en", typed, s, f"en-2op-{i}")

# PT: accent strip + two typos (50)
for i, s in enumerate(PT_CLEAN[40:]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 2, random, allow_first=False, allow_space=False)
    add(2, "pt", typed, s, f"pt-acc-2op-{i}")

# Tech sentences (12): loanwords must stay verbatim
for i, s in enumerate(TECH_CLEAN):
    base = pt_unaccent(s) if not s[0].isascii() or any(c in ACCENT_MAP for c in s) else s
    typed = apply_noise(s, 1, random, allow_first=False, allow_space=False)
    add(2, "en" if s[0] in "wtr" else "pt", typed, s, f"tech-{i}")

# Porquês in context (10)
PORQUES = [
    ("pq voce nao veio ontem?", "por que você não veio ontem?"),
    ("nao fui pq estava muito cansado", "não fui porque estava muito cansado"),
    ("voce nao veio ontem, pq?", "você não veio ontem, por quê?"),
    ("nao sei o pq disso tudo", "não sei o porquê disso tudo"),
    ("pq ela demorou tanto assim?", "por que ela demorou tanto assim?"),
    ("fiz isso pq achei melhor pra voce", "fiz isso porque achei melhor pra você"),
    ("ninguem sabe o pq da briga", "ninguém sabe o porquê da briga"),
    ("ele foi embora, pq mesmo?", "ele foi embora, por quê mesmo?"),
    ("nao ligou pq o telefone morreu", "não ligou porque o telefone morreu"),
    ("qual o pq de tanta pressa agora?", "qual o porquê de tanta pressa agora?"),
]
for i, (t, e) in enumerate(PORQUES):
    add(2, "pt", t, e, f"porques-{i}")

# Homographs / short words in context (8)
HOMO = [
    ("eu so quero um cafe agora", "eu só quero um café agora"),
    ("ela nao so tem razao como e gentil", "ela não só tem razão como é gentil"),
    ("so um momento, ja volto", "só um momento, já volto"),
    ("nao so eu mas todos gostaram", "não só eu mas todos gostaram"),
    ("meu amigo nao e voce", "meu amigo não é você"),
    ("a festa nao e hoje, e amanha", "a festa não é hoje, é amanhã"),
    ("ele e ela vao juntos", "ele e ela vão juntos"),
    ("voce e eu contra o mundo", "você e eu contra o mundo"),
]
for i, (t, e) in enumerate(HOMO):
    add(2, "pt", t, e, f"homo-{i}")

# Do-no-harm clean passthrough (25): typed == expected
DNH = [
    "the quick brown fox jumps over the lazy dog",
    "I really think we should talk about this later",
    "everything is working exactly as expected now",
    "she was there when everything happened yesterday",
    "their house is over there by the old bridge",
    "I thought about it though it was really tough",
    "we were here before anyone else arrived",
    "you're the best friend anyone could ask for",
    "it is not about who wins but how you play",
    "then we went there again the next day",
    "eu mas você sabe o que houve lá",
    "o palavrão não pode ser censurado aqui",
    "vc viu o que ele fez ontem? muito bom",
    "blz, eu levo o café da próxima vez",
    "bora jogar ranked hoje à noite galera",
    "kkkk ele não sabe jogar nada nesse jogo",
    "eu tentei mas não deu certo de novo",
    "esse pão de queijo está uma delícia",
    "ele sempre chega atrasado mesmo",
    "você já almoçou hoje? eu ainda não",
]
for i, s in enumerate(DNH):
    add(2, "pt" if any(c in s for c in "ãáàâéêíóôõúç") or s.split(" ")[0] in
        ("eu", "o", "vc", "blz", "bora", "kkkk", "essa", "ele", "voce") else "en", s, s, f"dnh-{i}")

# ============================================================================
# T3 HARD (~120): space shifts, first-letter typos, retro flips, syntax lock
# ============================================================================

# EN first-letter typos (25)
for i, s in enumerate(EN_CLEAN[:25]):
    typed = apply_noise(s, 1, random, allow_first=True, allow_space=False)
    # force a first-letter op at least once in a while; if none, try explicit first-letter variants
    if typed == s:
        words = s.split(" ")
        for wi, w in enumerate(words):
            v = word_variants(w)
            if "first" in v:
                _, t = v["first"][0]
                words[wi] = t
                typed = " ".join(words)
                break
    if typed != s:
        add(3, "en", typed, s, f"en-first-{i}")

# PT accent strip + first-letter typos (20)
for i, s in enumerate(PT_CLEAN[:20]):
    base = pt_unaccent(s)
    words = base.split(" ")
    done = False
    for wi, w in enumerate(words):
        v = word_variants(w)
        if "first" in v:
            _, t = v["first"][0]
            words[wi] = t
            done = True
            break
    if done:
        add(3, "pt", " ".join(words), s, f"pt-first-{i}")

# Space-shift cases (25): merge/split realistic thumb-space errors
SPACESHIFT = [
    ("this is reall ygreat my friend", "this is really great my friend"),
    ("i finishe dthe report yesterday", "i finished the report yesterday"),
    ("we shoul dgo home now honestly", "we should go home now honestly"),
    ("als o i want to say something", "also i want to say something"),
    ("the meeting starte dat ten sharp", "the meeting started at ten sharp"),
    ("she wa sthere all day long", "she was there all day long"),
    ("everything work sas expected now", "everything works as expected now"),
    ("they arrive daround noon today", "they arrived around noon today"),
    ("please sen dme the file today", "please send me the file today"),
    ("i cant fin dmy keys anywhere", "i can't find my keys anywhere"),
    ("eu nece ssito comprar pao hoje", "eu preciso comprar pão hoje"),
    ("meu amig ova viajar amanha", "meu amigo vai viajar amanhã"),
    ("nao sei o que aconteceu com ele", "não sei o que aconteceu com ele"),
    ("voce quer um cafe agora ou nao", "você quer um café agora ou não"),
    ("a reuniao comeca sem minha presenca", "a reunião começa sem minha presença"),
    ("ele sempre chega atrasado nas segundas", "ele sempre chega atrasado nas segundas"),
    ("precisamos falar sobre isso hoje", "precisamos falar sobre isso hoje"),
    ("o cachorro latiu a noite toda", "o cachorro latiu a noite toda"),
    ("eu gosto muito desse teclado novo", "eu gosto muito desse teclado novo"),
    ("meu irmao vai me visitar domingo", "meu irmão vai me visitar domingo"),
]
for i, (t, e) in enumerate(SPACESHIFT[:20]):
    add(3, "pt" if i >= 10 else "en", t, e, f"spshift-{i}")
# PT accent+space-shift combined (5)
for i, s in enumerate(PT_CLEAN[25:30]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 1, random, allow_first=False, allow_space=True)
    add(3, "pt", typed, s, f"pt-spshift-{i}")

# Retro EN<->PT flips (15): start in one language, switch mid-conversation
RETRO = [
    ("hello my friend, tudo bem com voce amanha?", "hello my friend, tudo bem com você amanhã?"),
    ("i will be there soon, eu juro por isso", "i will be there soon, eu juro por isso"),
    ("thanks a lot, voce e muito gentil comigo", "thanks a lot, você é muito gentil comigo"),
    ("see you tomorrow, a gente se fala depois", "see you tomorrow, a gente se fala depois"),
    ("nao entendi nada, can you explain that again?", "não entendi nada, can you explain that again?"),
    ("eu preciso de ajuda with this firmware build", "eu preciso de ajuda with this firmware build"),
    ("the meeting was long, mas foi bem produtivo", "the meeting was long, mas foi bem produtivo"),
    ("i love this song, e essa banda e muito boa", "i love this song, e essa banda é muito boa"),
    ("desculpa o atraso, my bus was really late today", "desculpa o atraso, my bus was really late today"),
    ("vou ficar em casa hoje, i need to rest a bit", "vou ficar em casa hoje, i need to rest a bit"),
]
for i, (t, e) in enumerate(RETRO):
    add(3, "en", t, e, f"retro-{i}")

# Syntax lock / code passthrough (10): typed == expected
CODE = [
    "git push origin main --force",
    "curl -sL https://api.example.com | jq .name",
    "int main(void) { return 0; }",
    "sudo nmap -sS -sV 192.168.1.0/24",
    "myVariableName = getValue(userInput);",
    "docker run --rm -it ubuntu:22.04 bash",
    "cd /home/user/projects && make -j8",
    "if (x >= 10 && y != 0) { doSomething(); }",
    "SELECT * FROM users WHERE id = $1;",
    "npm install && npm run dev -- --host",
]
for i, s in enumerate(CODE):
    add(3, "en", s, s, f"code-{i}")

# CamelCase lock (5)
for i, s in enumerate([
    "use myConfigFile in the project today",
    "the getUserData function works fine",
    "set the maxRetryCount to zero now",
    "call updateUserInfo before you logout",
    "the dataSnapshot arrived very late",
]):
    add(3, "en", s, s, f"camel-{i}")

# Two-op PT harder combos (35)
for i, s in enumerate(PT_CLEAN[20:55]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 2, random, allow_first=True, allow_space=True)
    if typed != s:
        add(3, "pt", typed, s, f"pt-hard2-{i}")

# Two-op EN harder combos (10)
for i, s in enumerate(EN_CLEAN[:10]):
    typed = apply_noise(s, 2, random, allow_first=True, allow_space=True)
    if typed != s:
        add(3, "en", typed, s, f"en-hard2-{i}")

# ============================================================================
# T4 HUMAN-LEVEL (~110): bursts, real-word swaps, deferred lattice, mangled PT
# ============================================================================

# Real-word swaps resolved by context.
# v4.2 re-curation (per review):
#   - removed "i form believe" (4-edit repair no generator proposes) and
#     "eu mas voce sabe o que houve la" (ill-defined: expectation contradicts
#     the PT auto-accent design).
#   - PT cases keep auto-accenting in the expectation ("nao" -> "não") and
#     "massa" (valid PT-BR slang) must NOT be rewritten to "bom" -- it now
#     doubles as an e->é + do-no-harm-slang case.
SWAPS = [
    ("the phase ends when you press enter", "the phrase ends when you press enter"),
    ("i tough so when he said that yesterday", "i thought so when he said that yesterday"),
    ("its really tough to pass this exam", "it is really tough to pass this exam"),
    ("i dont want to go their today", "i don't want to go there today"),
    ("we went their house last night", "we went to their house last night"),
    ("then we should leave now than later", "then we should leave now rather than later"),
    ("lets meat at the station at nine", "lets meet at the station at nine"),
    ("he dose not know about the meeting", "he does not know about the meeting"),
    ("this is a grate opportunity for us", "this is a great opportunity for us"),
    ("i hace a question about the report", "i have a question about the report"),
    ("she has ben waiting for two hours", "she has been waiting for two hours"),
    ("nao fase sentido ficar aqui agora", "não faz sentido ficar aqui agora"),
    ("ele e muito massa esse teclado novo", "ele é muito massa esse teclado novo"),
]
SWAPS_LANG = ["en"] * 11 + ["pt", "pt"]
for i, (t, e) in enumerate(SWAPS):
    add(4, SWAPS_LANG[i], t, e, f"swap-{i}")

# Mangled multi-error PT (25): me uamig style
MANGLED_PT = [
    ("me uamig otudo be mcom voce?", "meu amigo tudo bem com você?"),
    ("nao coi ontem pq esta chovnedo muito", "não fui ontem porque estava chovendo muito"),
    ("voce tem razao, mas eu nao ocrdito", "você tem razão, mas eu não acredito"),
    ("eu peciso ir no mercado amanha cde manha", "eu preciso ir no mercado amanhã de manhã"),
    ("a fesa foi muito boa, todos gostaam", "a festa foi muito boa, todos gostaram"),
    ("meu compiuter esta lento demaiss hoje", "meu computer está lento demais hoje"),
    ("voce pode me ajudr com isso por favro?", "você pode me ajudar com isso por favor?"),
    ("nao consiguo entedner nada dessa aula", "não consigo entender nada dessa aula"),
    ("a gane deveria cheagr mais cedo amanha", "a gente deveria chegar mais cedo amanhã"),
    ("ele sempre esquec e as chaves em casa", "ele sempre esquece as chaves em casa"),
]
for i, (t, e) in enumerate(MANGLED_PT):
    add(4, "pt", t, e, f"mangled-pt-{i}")

# Multi-error EN bursts (25): 3 ops incl. first-letter + space
for i, s in enumerate(EN_CLEAN[10:35]):
    typed = apply_noise(s, 3, random, allow_first=True, allow_space=True)
    if typed != s:
        add(4, "en", typed, s, f"en-burst-{i}")

# Multi-error PT bursts (25): accent strip + 3 ops
for i, s in enumerate(PT_CLEAN[10:35]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 3, random, allow_first=True, allow_space=True)
    if typed != s:
        add(4, "pt", typed, s, f"pt-burst-{i}")

# Mixed code-switching stress (15)
MIXED = [
    ("o kernel deu panic durante o boot hoje", "o kernel deu panic durante o boot hoje"),
    ("vou dar push no branch novo agora", "vou dar push no branch novo agora"),
    ("o docker build quebrou no passo tres", "o docker build quebrou no passo três"),
    ("rodando nmap contra o alvo agora", "rodando nmap contra o alvo agora"),
    ("o github actions falhou de novo, pqp", "o github actions falhou de novo, pqp"),
    ("abri o burp suite pra testar o endpoint", "abri o burp suite pra testar o endpoint"),
    ("o server caiu quando rodo o deploy", "o server caiu quando rodo o deploy"),
    ("preciso fazer debug nesse backend hoje", "preciso fazer debug nesse backend hoje"),
    ("o cache tava cheio e travou tudo", "o cache tava cheio e travou tudo"),
    ("fui de support na ranked e ganhamos", "fui de support na ranked e ganhamos"),
    ("que baita latência nesse jogo, pqp", "que baita latência nesse jogo, pqp"),
    ("o combo desse jogo tem timing apertado", "o combo desse jogo tem timing apertado"),
    ("kkkk morri de rir com esse clip", "kkkk morri de rir com esse clip"),
    ("bora de scrim amanha de noite galera", "bora de scrim amanhã de noite galera"),
    ("vc viu o gameplay dele ontem? insano", "vc viu o gameplay dele ontem? insano"),
]
for i, (t, e) in enumerate(MIXED):
    add(4, "pt", t, e, f"mixed-{i}")

# Lattice deferral resolution (15): ambiguous word fixed by later context
LATTICE = [
    ("mny friend will come with me", "my friend will come with me"),
    ("the phase ends when you type enter", "the phrase ends when you type enter"),
    ("i tough it was a good idea then", "i thought it was a good idea then"),
    ("we really need to tak about this", "we really need to talk about this"),
    ("she was their all day yesterday", "she was there all day yesterday"),
    ("the arae near the river is pretty", "the area near the river is pretty"),
    ("i form know what to say now", "i still know what to say now"),
    ("he tough the test was very hard", "he thought the test was very hard"),
    ("this oen is better than the other", "this one is better than the other"),
    ("i will meat you at the station", "i will meet you at the station"),
    ("eu acho que a fase agora e outra", "eu acho que a fase agora é outra"),
    ("nao sei se e verdade o que dizem", "não sei se é verdade o que dizem"),
    ("a esta proxima fica muito longe", "a estação próxima fica muito longe"),
    ("ele tem mas razao do que eu penso", "ele tem mais razão do que eu penso"),
    ("essa mesa e feita de madeira boa", "essa mesa é feita de madeira boa"),
]
for i, (t, e) in enumerate(LATTICE):
    add(4, "pt" if i >= 10 else "en", t, e, f"lattice-{i}")

# --- Variant pass B: different typos over the same pools (different seed) ---
rng_b = random.Random(998877)

# T1 variant B (60): EN + PT single ops, different choices
for i, s in enumerate(EN_CLEAN[:30]):
    typed = apply_noise(s, 1, rng_b, allow_first=False, allow_space=False)
    if typed != s:
        add(1, "en", typed, s, f"en-1opB-{i}")
for i, s in enumerate(PT_CLEAN[:30]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 1, rng_b, allow_first=False, allow_space=False)
    add(1, "pt", typed, s, f"pt-acc-1opB-{i}")

# T2 variant B (50)
for i, s in enumerate(EN_CLEAN[:25]):
    typed = apply_noise(s, 2, rng_b, allow_first=False, allow_space=True)
    if typed != s:
        add(2, "en", typed, s, f"en-2opB-{i}")
for i, s in enumerate(PT_CLEAN[:25]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 2, rng_b, allow_first=False, allow_space=True)
    if typed != s:
        add(2, "pt", typed, s, f"pt-2opB-{i}")

# T3 variant B: first-letter + space (30)
for i, s in enumerate(EN_CLEAN[25:40]):
    typed = apply_noise(s, 2, rng_b, allow_first=True, allow_space=True)
    if typed != s:
        add(3, "en", typed, s, f"en-3opB-{i}")
for i, s in enumerate(PT_CLEAN[55:70] if len(PT_CLEAN) > 55 else PT_CLEAN[:15]):
    base = pt_unaccent(s)
    typed = apply_noise(base, 2, rng_b, allow_first=True, allow_space=True)
    if typed != s:
        add(3, "pt", typed, s, f"pt-3opB-{i}")

# T2 second-sentence capitalization cases (6)
CAPS = [
    ("nao fui ontem. estava chovendo demais aqui", "não fui ontem. Estava chovendo demais aqui"),
    ("eu nao sei. mas acho que ele vem sim", "eu não sei. Mas acho que ele vem sim"),
    ("voce ligou? nao pude atender o telefone", "você ligou? Não pude atender o telefone"),
    ("we lost the game. it was really close though", "we lost the game. It was really close though"),
    ("i called you twice. didnt you hear the phone?", "i called you twice. Didnt you hear the phone?"),
    ("o show foi otimo! a banda tocou perfeitamente", "o show foi ótimo! A banda tocou perfeitamente"),
]
for i, (t, e) in enumerate(CAPS):
    add(2, "pt" if t[0] in "nveo" else "en", t, e, f"caps-{i}")

# T2 tech variants (6): typed==expected, loanwords survive even with typos around them
for i, (t, e) in enumerate([
    ("o kernel duu panic no boot de novo", "o kernel deu panic no boot de novo"),
    ("preciso atualizar o driver antes do benchamrk", "preciso atualizar o driver antes do benchmark"),
    ("o caceh do navegador tava cheio", "o cache do navegador tava cheio"),
    ("the branch broked the build again today", "the branch broke the build again today"),
    ("run the tests and puch the branch now", "run the tests and push the branch now"),
    ("o deploy do backned falhou de novo", "o deploy do backend falhou de novo"),
]):
    add(2, "pt" if t[0] in "oprn" else "en", t, e, f"techfix-{i}")

# ============================================================================
# Emit C table
# ============================================================================
def c_str(s: str) -> str:
    out = []
    for ch in s:
        if ch == '"':
            out.append('\\"')
        elif ch == "\\":
            out.append("\\\\")
        elif ord(ch) < 128:
            out.append(ch)
        else:  # UTF-8 byte escapes -> internal PT encoding happens in the runner
            out.append(ch)  # keep UTF-8, runner converts
    return '"' + "".join(out) + '"'

lines = ["// Generated by gen_v41_suite.py -- capacity suite for the v4.1 engine. Do not edit.",
         "#pragma once", "", "typedef struct {",
         "    const char *typed;", "    const char *expect;",
         "    uint8_t tier;  // 1 easy .. 4 human", "    uint8_t lang;  // 0 = start EN, 1 = start PT",
         "    const char *tag;", "} suite_case_t;", "",
         "static const suite_case_t SUITE[] = {"]

for tier, lang, typed, expected, tag in CASES:
    lines.append(f"    {{{c_str(typed)}, {c_str(expected)}, {tier}, {1 if lang == 'pt' else 0}, {c_str(tag)}}},")

lines.append("};")
lines.append(f"#define SUITE_COUNT {len(CASES)}")
lines.append("")

with open("/home/trecto/Projects/makes-sense-ref/test_v41_suite_data.h", "w", encoding="utf-8") as f:
    f.write("\n".join(lines))

from collections import Counter
c = Counter(t for t, *_ in CASES)
print(f"Generated {len(CASES)} cases: T1={c[1]}, T2={c[2]}, T3={c[3]}, T4={c[4]}")
