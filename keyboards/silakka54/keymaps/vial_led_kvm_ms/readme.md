# Silakka54 – Vial + LED + KVM + On-Keyboard Autocorrect (`vial_led_kvm_ms`)

Built on top of `vial_led_kvm_exp` (Vial, 8 layers, per-layer RP2040-Zero LED, UGREEN 50744 KVM support), with zero host software required.

## v4 – Unified Bilingual Word-Level GRU + Viterbi Lattice

v4 replaces the two 169 KB character-level transformers (11.8 ms/step) with a **single unified bilingual word-level model** that fixes whole phrases:

- **MKG4 model (775 KB Flash, 38 KB SRAM, ~1.1 ms/word @ 240 MHz):**
  - **Zipf-split 24-dim int8 word embeddings** (16,384 top bilingual words incl. compound `por_que`/`por_quê` tokens) + **8,192 FastText-style char 3-gram buckets** (covers rare PT-BR inflections, slang, tech) — all in XIP Flash, 0 B SRAM.
  - **Self-normalized 96-dim GRU** in SRAM (Q14 fixed-point, LUT sigmoid/tanh) with a dedicated **96-MAC logZ calibration head** so lattice Viterbi scores are true log-probabilities across branches.
  - Trained (`makes-sense-ref/train_v4_gru.py`) with an explicit self-normalization penalty, Silakka54 motor-noise contrastive examples, 4-porquês, confusables, code-switching, and a do-no-harm KEEP objective.
- **< 2 ms MKW3/MKBF fast-path** (unchanged from v3.1) instantly fixes unambiguous typos and PT auto-accents; ambiguous words (`pq`, `mny`, `phase`, `esta`) defer into a **5-word pipelined Viterbi lattice** (beam 3) whose right-hand context resolves them at the next word or sentence boundary (`the phase ends → the phrase ends`, `mny friend → my friend`).
- **Retro-fix on language flip:** when AUTO mode switches EN ↔ PT-BR mid-sentence, the last committed unknown word is re-scanned with the new dictionary and fixed retroactively (`me uamig otudo be mcom voce? → meu amigo tudo bem com você?`).
- **Loanword guard:** ≥5-letter words valid in the *other* language are never blind-accented (`panic` defers to the bilingual GRU, which picks contextually).
- **Space-shift with 1-edit tails:** `reall ygreate → really great`, `me uamig → meu amigo` (tail word recovered via `kb_words_find_edit1`).
- **Non-blocking 5–7 ms/key KVM replay TX queue** on Core 0 (keeps the 1000 Hz matrix scan alive during fix playback) + minimal-diff HID (only backspaces to the first changed character).
- Memory: Flash 88.7% (236 KB free), SRAM statics 63 KB + 195 KB heap (the model is no longer heap-copied — ~170 KB more free heap than v3.1).

## v3.1 – previous architecture (superseded)

## Highlights

- **Hands-free Automatic EN ↔ PT-BR Language Detection + Tech Vocabulary:**
  - Starts in **AUTO** mode at boot: automatically detects English vs Brazilian Portuguese on word 1 using both Flash wordlists + accent/stopword/1-edit cues, swaps the 169 KB active model in SRAM in `~4 ms`, and corrects/accents immediately with zero manual switching.
  - Phrase hysteresis keeps mid-sentence tech loanwords (*"vou dar push no github do firmware"*) from causing false flips.
  - **English (`S1 v2 distilled`, 169 KB):** distilled from a 6.8M-param char-level Llama teacher (`val_bpc = 1.696`, down from `1.897`), 43-symbol vocab, 30,000-word EN+tech MKW2 wordlist.
  - **Brazilian Portuguese (`S1 v2 distilled`, 169 KB):** distilled from a 6.8M-param PT-BR char-level Llama teacher (`val_bpc = 1.551`), 55-symbol vocab (`ç á à â ã é ê í ó ô õ ú`), 20,670-word clean PT-BR+tech wordlist, automatic **ABNT2 dead-key accenting**, and smart **`pq` → 4 *porquês*** (`por que`, `porque`, `por quê`, `porquê`). Model weights & script: [`Trecto/keyboard-169kb-pt-br`](https://huggingface.co/Trecto/keyboard-169kb-pt-br).
- **Split RP2040-Zero LEDs (`RGBLED_SPLIT { 1, 1 }`):**
  - General layer & Caps Lock brightness reduced to a soft glow (`28/255`).
  - **Right half LED only (`28/255` dim green)** lights up whenever the Portuguese model is active (auto-detected or manually locked), synced over TRRS.
- **Zero typing lag (Core 1 offload + 240 MHz + Q15 SRAM engine):**
  - Pure fixed-point Q15 / block-int16 inference with `int8` KV cache, active model weights copied into SRAM, and an SRAM-resident 32-bit word-packed matmul kernel running on **RP2040 Core 1** via ChibiOS (`RP_CORE1_START`).
  - Core 0 handles USB/matrix scanning with `0.00 ms` stall; Core 1 parks safely in SRAM during Vial EEPROM flash writes.
  - **11.8 ms/step** (`758 ms` for 64 steps @ 240 MHz, 1.15V VREG — ~56× faster than stock soft-float on RP2040).
  - Retroactive 14-char splicing lets you keep typing while Core 1 finishes scoring the previous word.
- **Contextual, Space-Shift, 2-Word Lookback & Auto-Cap Fixes (EN + PT-BR):**
  - Punctuation-triggered fixes (`. , ! ? ; :`) in addition to Space.
  - **Space-shift & merge fixer:** repairs early/late spaces (`als o → also`, `finishe d → finished`, `reall ygreat → really great`, `me uamigo → meu amigo`, `tud obem → tudo bem`).
  - **2-word bidirectional lookback:** re-scores ambiguous previous words once the next word lands (`mny friend → my friend`).
  - **Portuguese 4 *porquês*:** `pq` expands contextually to `por que`, `porque`, `por quê`, or `porquê`.
  - **Auto-capitalization (`0 ms`):** proper nouns/pronouns (`i → I`, `english → English`, `portuguese → Portuguese`, `brazil`/`brasil`, `github → GitHub`, days/months) + sentence-start capitals after `. ! ?`.
  - Edit-distance-2 fallback for words ≥ 5 chars and curated EN + PT-BR confusable tables.
- **Gaming-safe without a gaming layer:**
  - Automatically drops held keys (> 220 ms) and multi-key chords (> 90 ms) so WASD / gaming inputs never trigger autocorrect.
- **KVM compatibility:**
  - Retains all `vial_led_kvm_exp` USB descriptor options and adds a 2 ms inter-key delay on fix playback for clean HID delivery through KVM switches.

## Vial Custom Keycodes (*User* tab)

| Key     | Action |
|---------|--------|
| KVM Tgl | Alternate between KVM channel 1 and 2 |
| KVM 1   | Switch to KVM channel 1 |
| KVM 2   | Switch to KVM channel 2 |
| MS Tgl  | Cycle autocorrect: **AUTO → EN → PT-BR → Off** (starts in AUTO) |
| MS Stat | Type live Core 1 Q15 vs float benchmark & status |
| MS EN   | Switch autocorrect directly to **English** |
| MS PT   | Switch autocorrect directly to **Brazilian Portuguese** |
| MS Off  | Disable autocorrect |

## Memory Footprint (RP2040-Zero, 2 MB Flash / 264 KB SRAM)

- **Flash:** ~626 KB / 2,088 KB (30.0%) — holds QMK + Vial + both EN & PT-BR S1 weights + both MKW2 wordlists
- **RAM:** ~252 KB / 270 KB (93.2%) — holds active 169 KB model in SRAM + Core 1 stack + ChibiOS

## Build

```bash
# USB plugged into left half (recommended)
make silakka54:vial_led_kvm_ms EXTRAFLAGS=-DMASTER_LEFT

# USB plugged into right half
make silakka54:vial_led_kvm_ms EXTRAFLAGS=-DMASTER_RIGHT
```

Run `make clean` between `MASTER_LEFT` and `MASTER_RIGHT` builds. Flash the resulting `.uf2` to **both** halves (RP2040 bootloader → `RPI-RP2`), then restore your `.vil` layout in Vial.

## Credits

- Upstream keyboard & LED base: [Squalius-cephalus/silakka54](https://github.com/Squalius-cephalus/silakka54)
- On-keyboard transformer architecture & English `S1` model: [makes-sense/keyboard-36kb](https://huggingface.co/makes-sense/keyboard-36kb) / [narasim-teja/halo](https://github.com/narasim-teja/halo)
