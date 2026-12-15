#!/usr/bin/env python3
"""Standalone Tier-2 MKBF Bloom rebuild (no torch), v4.1.1.

Rebuilds ms_bloom_{en,pt}_data.c from the same sources as build_tier2_bloom.py, but with the
uint64-exact hash semantics the C fix now relies on, minus junk words that the revived Bloom
exposed ("dont", "adn", "als", contraction-shaped non-words). Tier-1 sets are decoded from the
current MKW3 dictionaries so no corpus pass can drift them.
"""
import collections
import gzip
import json
import math
import re
import struct
from pathlib import Path

REF = Path("/home/trecto/Projects/makes-sense-ref")
MS = Path("/home/trecto/Projects/vial-qmk/keyboards/silakka54/keymaps/vial_led_kvm_ms/ms")

PT_ACCENT_MAP = {"á":0x80,"à":0x81,"â":0x82,"ã":0x83,"é":0x84,"ê":0x85,"í":0x86,
                 "ó":0x87,"ô":0x88,"õ":0x89,"ú":0x8A,"ç":0x8B}

def word_to_bytes_pt(w):
    out = bytearray()
    for c in w:
        if "a" <= c <= "z":
            out.append(ord(c))
        elif c in PT_ACCENT_MAP:
            out.append(PT_ACCENT_MAP[c])
        else:
            return None
    return bytes(out) if out else None

def word_to_bytes_en(w):
    out = bytearray()
    for c in w:
        if ("a" <= c <= "z") or ("A" <= c <= "Z") or c == "'":
            out.append(ord(c.lower()))
        else:
            return None
    return bytes(out) if out else None

def parse_mkw3(path: Path):
    src = path.read_text(encoding="utf-8")
    vals = [int(x) for x in src.split("{",1)[1].split("}",1)[0].replace("\n"," ").split(",")]
    data = bytes(v & 0xFF for v in vals if v >= 0)
    assert data[:4] == b"MKW3"
    n, nb, bs = struct.unpack("<HHB", data[4:9])
    offs = [struct.unpack("<I", data[12+i*4:16+i*4])[0] for i in range(nb)]
    stream = data[12+nb*4:]
    words = set()
    for b in range(nb):
        p = offs[b]; cnt = min(bs, n - b*bs); cur = b""
        for _ in range(cnt):
            shared = stream[p]; slen = stream[p+1]; p += 3  # rank byte skipped
            cur = cur[:shared] + stream[p:p+slen]; p += slen
            words.add(cur)
    return words

def fnv1a_32(data, seed):
    h = seed
    for b in data:
        h ^= b
        h = (h * 0x01000193) & 0xFFFFFFFF
    return h

def pack_mkbf(encoded_words, bits_per_word=20, k=14):
    uniq = sorted(set(encoded_words))
    n = len(uniq)
    nbytes = max(1024, (n * bits_per_word + 7) // 8)
    nbytes = (nbytes + 3) & ~3
    nbits = nbytes * 8
    buf = bytearray(nbytes)
    for w in uniq:
        h1 = fnv1a_32(w, 0x811C9DC5)
        h2 = fnv1a_32(w, 0x9E3779B9) | 1
        for i in range(k):
            bit = (h1 + i * h2) % nbits   # unbounded int == the C uint64 semantics
            buf[bit >> 3] |= 1 << (bit & 7)
    hdr = struct.pack("<4sIBBBB", b"MKBF", nbits, k, 0, 0, 0)
    return hdr + bytes(buf)

def write_c_array(path: Path, sym: str, data: bytes, comment: str):
    rows = [", ".join(str(b) for b in data[i:i+24]) for i in range(0, len(data), 24)]
    src = (f"// {comment}\n#include <stdint.h>\n\n"
           f"const uint8_t {sym}[{len(data)}] __attribute__((aligned(4))) = {{\n    "
           + ",\n    ".join(rows) + "\n};\n")
    path.write_text(src, encoding="utf-8")

# Words that must NEVER be treated as valid (they are typos of apostrophe contractions,
# or cross-language junk that the original scrape let through).
JUNK = {
    "dont", "cant", "whats", "hes", "shes", "im", "ive", "doesnt", "wasnt", "didnt",
    "isnt", "arent", "wont", "lets", "thats", "theres", "youre", "couldnt", "shouldnt",
    "weve", "theyre", "als", "adn", "cae", "idve", "didn", "dind",
}

PT_BAN = {
    "pq", "nao", "voce", "voces", "tambem", "coracao", "informacao", "amanha", "dificil",
    "otimo", "cafe", "entao", "ja", "so", "ate", "pao", "paes", "mae", "irmao", "ninguem",
    "alguem", "estao", "sao", "palavroes", "palavrao", "otario", "otaria", "desgraca",
    "desgracado", "cuzao", "fodao", "ne", "repositorio", "codigo", "memoria", "latencia",
    "otimizacao", "configuracao", "instalacao", "atualizacao", "autenticacao", "inferencia",
    "quantizacao", "parametro", "variavel", "resolucao", "possivel", "impossivel", "necessario",
    "facil", "rapido", "proximo", "ultimo", "unico", "basico", "logico", "automatico", "mecanico",
    "portugues", "ingles", "frances", "japones", "chines", "alemao",
    "the", "and", "you", "that", "this", "with", "have", "from", "they", "would", "there",
    "their", "what", "which", "when", "where", "will", "been", "were", "was", "not", "your",
    "our", "his", "her", "she", "him", "could", "should", "did", "does", "hello", "thanks",
    "please", "sorry", "yes", "yeah", "maybe", "always", "never", "still", "because",
    "through", "though", "thought", "tough", "today", "tomorrow", "yesterday", "right",
    "good", "great", "nice", "need", "want", "going", "make", "work", "friend",
}

EN_BAN = {
    "imrpove", "tehre", "shon", "keybaord", "firwmare", "githbu", "dockre", "comimt", "bencmark",
    "hte", "nad", "taht", "adn", "dnot", "thsi", "tonigth", "tommorow", "definately", "beleive",
    "seperate", "occurence", "recieved", "freind", "wnat", "plese", "anwser", "alredy", "surprize",
    "lpease", "rram", "pyde", "maanha", "mutio", "seneca", "depoi", "graa", "conesrtou", "rea",
    "precosa", "paru", "storr", "fibe", "bme", "nossp", "estudaa", "veraso", "anrigo", "tasred",
    "niight", "monht", "maret", "wel", "lef", "gane", "ceso", "amhca", "amaha",
} | JUNK

PT_WORD_RE = re.compile(r"[a-záàâãéêíóôõúç]+")
WORD_EN_RE = re.compile(r"[a-z]+(?:'[a-z]+)?")

def main():
    # ---------- PT ----------
    pt_cnt = collections.Counter()
    with open(REF / "pt_data/pt_train.txt", encoding="utf-8") as f:
        for line in f:
            for w in PT_WORD_RE.findall(line.lower()):
                if 1 <= len(w) <= 24:
                    pt_cnt[w] += 1
    usp = set()
    for raw in (REF / "dicts/br-utf8.txt").read_text(encoding="utf-8", errors="ignore").splitlines():
        w = raw.strip().lower()
        if w and word_to_bytes_pt(w):
            usp.add(w)
    pt_t1 = parse_mkw3(MS / "ms_words_pt_data.c")
    pt_t1_str = {w.decode("latin1") for w in pt_t1}
    # decode back to unicode strings for counting consistency
    inv = {v: k for k, v in PT_ACCENT_MAP.items()}
    pt_t1_words = set()
    for wb in pt_t1:
        s = "".join(chr(c) if c < 128 else inv.get(c, "?") for c in wb)
        if "?" not in s:
            pt_t1_words.add(s)
    ban = PT_BAN | JUNK
    usp_by_freq = sorted(usp - ban, key=lambda w: (-pt_cnt.get(w, 0), len(w), w))
    pt_t2 = set(pt_t1_words) - ban
    for w in usp_by_freq:
        if len(pt_t2) >= 130000:
            break
        if pt_cnt.get(w, 0) < 3 and not (5 <= len(w) <= 15):
            continue
        pt_t2.add(w)
    pt_enc = [b for w in pt_t2 if (b := word_to_bytes_pt(w))]
    mkbf_pt = pack_mkbf(pt_enc)
    write_c_array(MS / "ms_bloom_pt_data.c", "ms_bloom_pt_data", mkbf_pt,
                  f"Generated PT-BR Tier-2 MKBF validity Bloom filter ({len(pt_enc)} words, "
                  f"{len(mkbf_pt)} bytes, 20b/word). v4.1.1 rebuild: uint64-exact hash + junk-free. Do not edit.")
    print(f"PT Tier-2: {len(pt_enc):,} words ({len(mkbf_pt):,} B)")

    # ---------- EN ----------
    en_cnt = collections.Counter()
    with gzip.open(REF / "pt_data/oasst2.jsonl.gz", "rt", encoding="utf-8") as f:
        for line in f:
            obj = json.loads(line)
            if obj.get("lang") != "en":
                continue
            for w in WORD_EN_RE.findall(obj.get("text", "").lower()):
                if 1 <= len(w) <= 24:
                    en_cnt[w] += 1
    alpha = set()
    for raw in (REF / "dicts/words_alpha.txt").read_text(encoding="utf-8").splitlines():
        w = raw.strip().lower()
        if w and word_to_bytes_en(w):
            alpha.add(w)
    en_t1 = parse_mkw3(MS / "ms_words_en_data.c")
    en_ban = EN_BAN
    alpha_by_freq = sorted(alpha - en_ban, key=lambda w: (-en_cnt.get(w, 0), len(w), w))
    en_t2 = {w.decode("latin1") for w in en_t1} - en_ban
    for w in alpha_by_freq:
        if len(en_t2) >= 70000:
            break
        en_t2.add(w)
    en_enc = [b for w in en_t2 if (b := word_to_bytes_en(w))]
    mkbf_en = pack_mkbf(en_enc)
    write_c_array(MS / "ms_bloom_en_data.c", "ms_bloom_en_data", mkbf_en,
                  f"Generated EN Tier-2 MKBF validity Bloom filter ({len(en_enc)} words, "
                  f"{len(mkbf_en)} bytes, 20b/word). v4.1.1 rebuild: uint64-exact hash + junk-free. Do not edit.")
    print(f"EN Tier-2: {len(en_enc):,} words ({len(mkbf_en):,} B)")

if __name__ == "__main__":
    main()
