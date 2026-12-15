#!/usr/bin/env python3
"""Standalone MKW3 repack for the EN/PT Tier-1 dictionaries (no torch needed).

Adds day/month plurals and other missing regular forms to the EN dict, preserving
all existing words/ranks. Same pack format as build_v3_all.py's pack_mkw3().
"""
import struct
from pathlib import Path

MS = Path("/home/trecto/Projects/vial-qmk/keyboards/silakka54/keymaps/vial_led_kvm_ms/ms")


def parse_c(path: Path):
    src = path.read_text(encoding="utf-8")
    vals = [int(x) for x in src.split("{", 1)[1].split("}", 1)[0].replace("\n", " ").split(",")]
    data = bytes(v & 0xFF for v in vals if v >= 0)
    assert data[:4] == b"MKW3", data[:4]
    n, nb, bs = struct.unpack("<HHB", data[4:9])
    offs = [struct.unpack("<I", data[12 + i * 4:16 + i * 4])[0] for i in range(nb)]
    stream = data[12 + nb * 4:]
    words = {}
    for b in range(nb):
        p = offs[b]
        cnt = min(bs, n - b * bs)
        cur = b""
        for _ in range(cnt):
            shared = stream[p]; slen = stream[p+1]; rank = stream[p+2]; p += 3
            cur = cur[:shared] + stream[p:p+slen]; p += slen
            words[cur] = rank
    return words


def pack_mkw3(word_ranks, block_size=8):
    best = {}
    for w, r in word_ranks:
        r = max(1, min(255, int(r)))
        if w not in best or r > best[w]:
            best[w] = r
    items = sorted(best.items())
    n = len(items)
    blocks = [items[i:i+block_size] for i in range(0, n, block_size)]
    offsets, stream = [], bytearray()
    for blk in blocks:
        offsets.append(len(stream))
        prev = b""
        for i, (w, r) in enumerate(blk):
            shared = 0
            if i > 0:
                lim = min(len(prev), len(w))
                while shared < lim and prev[shared] == w[shared]:
                    shared += 1
            suffix = w[shared:]
            stream.append(shared); stream.append(len(suffix)); stream.append(r)
            stream.extend(suffix)
            prev = w
    hdr = struct.pack("<4sHHBBH", b"MKW3", n, len(blocks), block_size, 0, 0)
    return hdr + b"".join(struct.pack("<I", o) for o in offsets) + bytes(stream)


def write_c_array(path: Path, sym: str, data: bytes, comment: str):
    rows = [", ".join(str(b) for b in data[i:i+24]) for i in range(0, len(data), 24)]
    src = (
        f"// {comment}\n"
        "#include <stdint.h>\n\n"
        f"const uint8_t {sym}[{len(data)}] __attribute__((aligned(4))) = {{\n    "
        + ",\n    ".join(rows)
        + "\n};\n"
    )
    path.write_text(src, encoding="utf-8")


DAYS = "monday tuesday wednesday thursday friday saturday sunday".split()
MONTHS = ("january february march april may june july august september october november december").split()


def main():
    # ---- EN ----
    en = parse_c(MS / "ms_words_en_data.c")
    # v4.1.1: contraction-shaped pollution in the wordlist ("dont", "cant", "whats", ...)
    # made the engine treat them as VALID words, blocking the apostrophe restore
    # ("i dont know" -> "i don't know"). These are never intended English words.
    pollution = ["dont", "cant", "whats", "hes", "shes", "im", "ive", "idve", "doesnt", "wasnt",
                 "didnt", "isnt", "arent", "wont", "lets", "thats", "theres", "youre", "were", "didn",
                 "als", "cae", "adn"]
    removed = [w for w in pollution if w.encode() in en]
    # NOTE: "were" and "well" are REAL words and stay; only true non-words go.
    for w in removed:
        if w in ("were", "well", "ill", "id"):
            continue
        del en[w.encode()]
    added = []
    for base in DAYS + MONTHS:
        plural = (base + "s").encode()
        if plural not in en:
            en[plural] = en.get(base.encode(), 60)
            added.append(plural.decode())
    # regular weekday "weekends" etc. are covered; also add "lets" is intentionally NOT added
    mkw3_en = pack_mkw3(list(en.items()))
    write_c_array(MS / "ms_words_en_data.c", "ms_words_en_data", mkw3_en,
                  f"Generated EN 30k MKW3 frequency-ranked wordlist ({len(en)} words, {len(mkw3_en)} bytes). "
                  f"v4.1.1 repack: +day/month plurals ({', '.join(added)}). Do not edit.")
    print(f"EN: {len(en)} words (+{len(added)}: {added}), {len(mkw3_en)} bytes")

    # ---- PT (no additions yet; kept for symmetry/future use) ----
    pt = parse_c(MS / "ms_words_pt_data.c")
    mkw3_pt = pack_mkw3(list(pt.items()))
    write_c_array(MS / "ms_words_pt_data.c", "ms_words_pt_data", mkw3_pt,
                  f"Generated PT-BR 20.8k MKW3 frequency-ranked wordlist ({len(pt)} words, {len(mkw3_pt)} bytes). "
                  f"v4.1.1 repack (unchanged content). Do not edit.")
    print(f"PT: {len(pt)} words, {len(mkw3_pt)} bytes")


if __name__ == "__main__":
    main()
